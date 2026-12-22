// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_DETAIL_WRITE_PACKET_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_DETAIL_WRITE_PACKET_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/options.hpp>
#include <webcpp/data_formats/bencode/sink.hpp>

#include <boost/charconv/to_chars.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::bencode::detail {

/** Stages one wire token for either push or pull traversal.

 Only punctuation and the decimal length need internal storage. The body
 stays borrowed until the synchronous send or the last pull of this token.
*/
class write_packet {
    std::array<char, std::numeric_limits<std::size_t>::digits10 + 2> header_{};
    std::string_view prefix_{};
    byte_view body_{};
    bool integer_end_{};
    std::size_t total_{};
    std::size_t tokens_{};
    std::optional<diagnostic> failure_{};

    [[nodiscard]] byte_view next_part() const noexcept {
        if (!prefix_.empty()) {
            return as_bytes(prefix_);
        }
        if (!body_.empty()) {
            return body_;
        }
        return integer_end_ ? as_bytes("e") : byte_view{};
    }

    void advance(std::size_t n) noexcept {
        total_ += n;
        if (!prefix_.empty()) {
            prefix_.remove_prefix(n);
        } else if (!body_.empty()) {
            body_ = body_.subspan(n);
        } else {
            integer_end_ = false;
        }
    }

    result<void> prepare(std::string_view prefix, byte_view body, bool integer_end,
                         bool closing = false) {
        if (!closing) {
            if (tokens_ >= bounds.max_tokens) {
                return reject(errc::token_limit_exceeded);
            }
            ++tokens_;
        }
        auto const available = bounds.max_output_size - total_;
        auto const overhead = prefix.size() + static_cast<std::size_t>(integer_end);
        if (overhead > available || body.size() > available - overhead) {
            return reject(errc::output_limit_exceeded);
        }
        prefix_ = prefix;
        body_ = body;
        integer_end_ = integer_end;
        return {};
    }

public:
    /** Logical resource budgets for this traversal. */
    limits bounds;

    /** Starts an empty packet with the selected budgets. */
    explicit write_packet(serialize_options options = {}) : bounds(options.limits) {}

    /** Prevents copying a prefix that points into the packet itself. */
    write_packet(write_packet const&) = delete;
    /** Prevents assignment of a borrowed prefix to another packet. */
    write_packet& operator=(write_packet const&) = delete;

    /** Discards pending data, progress and any prior failure. */
    void reset(serialize_options options) noexcept {
        bounds = options.limits;
        total_ = tokens_ = 0;
        prefix_ = {};
        body_ = {};
        integer_end_ = false;
        failure_.reset();
    }

    /** Returns the byte count accepted across all tokens. */
    [[nodiscard]] std::size_t total() const noexcept { return total_; }

    /** Returns the first failure, if recorded. */
    [[nodiscard]] auto const& failure() const noexcept { return failure_; }

    /** Tests whether every part of this token has been emitted. */
    [[nodiscard]] bool empty() const noexcept {
        return prefix_.empty() && body_.empty() && !integer_end_;
    }

    /** Records the first error with the confirmed prefix length. */
    diagnostic reject(errc code) noexcept {
        if (!failure_) {
            failure_ = fail(code, total_, stage::serialize);
        }
        return *failure_;
    }

    /** Stages a container delimiter and counts opening markers as tokens. */
    result<void> marker(char c) {
        header_.front() = c;
        return prepare({header_.data(), 1}, {}, false, c == 'e');
    }

    /** Stages a minimal length prefix and borrows the payload. */
    result<void> string(byte_view value) {
        if (value.size() > bounds.max_string_size) {
            return reject(errc::size_limit_exceeded);
        }
        auto* const first = header_.data();
        auto const end = boost::charconv::to_chars(first, first + header_.size() - 1, value.size());
        auto const digits = static_cast<std::size_t>(end.ptr - first);
        if (digits > bounds.max_length_digits) {
            return reject(errc::digit_limit_exceeded);
        }
        *end.ptr = ':';
        return prepare({first, digits + 1}, value, false);
    }

    /** Checks the signed decimal spelling and stages its delimiters. */
    result<void> integer(std::string_view decimal) {
        auto digits = decimal;
        if (digits.starts_with('-')) {
            digits.remove_prefix(1);
        }
        if (digits.empty() || (digits.front() == '0' && decimal.size() != 1)) {
            return reject(errc::invalid_integer);
        }
        if (digits.size() > bounds.max_integer_digits) {
            return reject(errc::digit_limit_exceeded);
        }
        for (auto const c : digits) {
            if (c < '0' || c > '9') {
                return reject(errc::invalid_integer);
            }
        }
        return prepare("i", as_bytes(decimal), true);
    }

    /** Sends each pending segment until completion or the first refusal. */
    template <byte_sink_for Sink>
    result<void> send(Sink& sink) {
        while (!empty()) {
            auto const part = next_part();
            auto const accepted = sink.write(part);
            if (!accepted) {
                failure_ = accepted.error();
                if (failure_->code == errc::success) {
                    failure_->code = errc::sink_error;
                }
                return *failure_;
            }
            advance(part.size());
        }
        return {};
    }

    /** Fills the destination up to the end of the pending token. */
    std::size_t copy_into(buffer output) noexcept {
        std::size_t n{};
        while (!empty() && !output.empty()) {
            auto const part = next_part();
            auto const take = (std::min)(part.size(), output.size());
            std::memcpy(output.data(), part.data(), take);
            advance(take);
            n += take;
            output = output.subspan(take);
        }
        return n;
    }
};

}  // namespace webcpp::data_formats::bencode::detail

#endif  // WEBCPP_DATA_FORMATS_BENCODE_DETAIL_WRITE_PACKET_HPP
