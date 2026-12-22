// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_PULL_ENCODER_HPP
#define WEBCPP_DATA_FORMATS_BSON_PULL_ENCODER_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/detail/stack.hpp>
#include <webcpp/data_formats/bson/detail/utf8.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <webcpp/wire/sink.hpp>

#include <boost/charconv/to_chars.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <string_view>

namespace webcpp::data_formats::bson {

/** The forward-only encoder behind the pull serializer.

    Every BSON length precedes its content, so output that is never revisited
    needs the lengths first. The pull encoder runs the same operations in two
    passes. The planning pass, between begin_plan() and end_plan(), writes
    nothing: it counts every byte and records the length of every document
    and array in pre-order in a table it owns. The writing pass then emits
    each length from the table as its container opens and checks it when the
    container closes. Both passes validate each operation exactly like
    encoder (placement, keys, UTF-8, every limit), so a source that is
    unchanged between the passes produces the planned bytes; a changed source
    is invalid_state, never wrong lengths.

    In the writing pass bytes go to a wire::packet: headers are copied, while
    keys, strings and binary data are borrowed until the packet delivers
    them. A key is only remembered by key(); its type byte, its bytes and its
    terminator are written when its value arrives. The table holds one 32-bit
    entry per document or array, the first 16 inline and the rest from the
    options' resource: at most max_document_size / 5 entries, because every
    document takes at least 5 bytes and the plan stops at the size limit.
*/
class pull_encoder {
public:
    /** The result of every operation. */
    using status = boost::system::result<void>;

private:
    using code = boost::system::error_code;

    enum class frame_kind : std::uint8_t { document, array };

    struct frame {
        std::size_t start;
        std::size_t declared;
        std::size_t slot;
        std::size_t count;
        frame_kind kind;
        bool key_pending;
    };

    wire::packet* packet_;
    serialize_options options_;
    detail::small_stack<std::uint32_t, 16> lengths_;
    detail::small_stack<frame, 16> frames_;
    std::string_view key_{};
    code failure_;
    std::size_t position_{};
    std::size_t next_length_{};
    std::size_t total_{};
    std::size_t terminators_{};
    bool planning_{};
    bool planned_{};
    bool done_{};

    static std::pmr::memory_resource* resource_of(serialize_options const& o) noexcept {
        return (o.resource != nullptr) ? o.resource : std::pmr::get_default_resource();
    }

    status reject(errc why) {
        failure_ = make_error_code(why);
        return failure_;
    }

    void emit(byte_view bytes) {
        if (!planning_ && !bytes.empty()) {
            code ec;
            packet_->write(bytes, ec);
        }
        position_ += bytes.size();
    }

    void lend(byte_view bytes) {
        if (!planning_ && !bytes.empty()) {
            code ec;
            packet_->write_borrowed(bytes, ec);
        }
        position_ += bytes.size();
    }

    template <class T>
    void emit_le(T v) {
        std::array<std::byte, sizeof(T)> bytes{};
        detail::store_le(bytes.data(), v);
        emit(bytes);
    }

    [[nodiscard]] bool fits(std::size_t n) const noexcept {
        auto const limit = (std::min)(options_.limits.max_document_size, format_max_size);
        return position_ <= limit && n <= limit - position_ &&
               terminators_ <= limit - position_ - n;
    }

    status elements_left(frame const& f) {
        if (f.count >= options_.limits.max_elements ||
            total_ >= options_.limits.max_total_elements) {
            return reject(errc::element_limit_exceeded);
        }
        return {};
    }

    /** Write the element header of a value of type t with at least n payload bytes. */
    status begin_value(element_type t, std::size_t n) {
        if (frames_.empty()) {
            if (done_) {
                return reject(errc::invalid_state);
            }
            if (t != element_type::document) {
                return reject(errc::root_not_document);
            }
            if (!fits(n)) {
                return reject(errc::document_too_large);
            }
            return {};
        }
        auto& f = frames_.top();
        auto const type = static_cast<std::byte>(t);
        if (f.kind == frame_kind::document) {
            if (!f.key_pending) {
                return reject(errc::missing_key);
            }
            if (!fits(key_.size() + 2 + n)) {
                return reject(errc::document_too_large);
            }
            emit({&type, 1});
            lend(as_bytes(key_));
            emit_le<std::uint8_t>(0);
            f.key_pending = false;
            return {};
        }
        if (auto ok = elements_left(f); !ok) {
            return ok;
        }
        std::array<std::byte, 26> header{};
        header[0] = type;
        auto* digits = reinterpret_cast<char*>(header.data() + 1);
        auto const r = boost::charconv::to_chars(digits, digits + 24, f.count);
        auto const width = static_cast<std::size_t>(r.ptr - digits);
        if (!fits(width + 2 + n)) {
            return reject(errc::document_too_large);
        }
        header[1 + width] = std::byte{0};
        emit(byte_view(header).first(width + 2));
        ++f.count;
        ++total_;
        return {};
    }

    status open(frame_kind kind) {
        if (failure_) {
            return failure_;
        }
        if (!planning_ && !planned_) {
            return reject(errc::invalid_state);
        }
        if (frames_.size() >= options_.limits.max_depth) {
            return reject(errc::depth_limit_exceeded);
        }
        auto const type = kind == frame_kind::array ? element_type::array : element_type::document;
        if (auto ok = begin_value(type, 5); !ok) {
            return ok;
        }
        std::size_t declared = 0;
        std::size_t slot = 0;
        if (planning_) {
            slot = lengths_.size();
            // The parentheses keep a windows.h max macro from expanding.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            lengths_.push(0, (std::numeric_limits<std::size_t>::max)());
        } else {
            if (next_length_ >= lengths_.size()) {
                return reject(errc::invalid_state);
            }
            declared = lengths_[next_length_++];
        }
        auto const start = position_;
        emit_le(static_cast<std::uint32_t>(declared));
        frames_.push(
            {
                .start = start,
                .declared = declared,
                .slot = slot,
                .count = 0,
                .kind = kind,
                .key_pending = false,
            },
            options_.limits.max_depth);
        ++terminators_;
        return {};
    }

    status close(frame_kind kind) {
        if (failure_) {
            return failure_;
        }
        if (frames_.empty() || frames_.top().kind != kind || frames_.top().key_pending) {
            return reject(errc::invalid_state);
        }
        emit_le<std::uint8_t>(0);
        --terminators_;
        auto const f = frames_.pop();
        auto const length = position_ - f.start;
        if (planning_) {
            lengths_[f.slot] = static_cast<std::uint32_t>(length);
        } else if (length != f.declared) {
            return reject(errc::invalid_state);
        }
        if (frames_.empty()) {
            done_ = true;
        }
        return {};
    }

    status check_text(std::string_view s) {
        if (detail::find_invalid_utf8(s)) {
            return reject(errc::invalid_utf8);
        }
        if (s.size() > options_.limits.max_string_size || s.size() >= format_max_size) {
            return reject(errc::size_limit_exceeded);
        }
        return {};
    }

    template <std::size_t N>
    status fixed(element_type t, std::array<std::byte, N> const& bytes) {
        if (failure_) {
            return failure_;
        }
        if (auto ok = begin_value(t, N); !ok) {
            return ok;
        }
        emit(bytes);
        return {};
    }

    status u64(element_type t, std::uint64_t v) {
        std::array<std::byte, 8> bytes{};
        detail::store_le(bytes.data(), v);
        return fixed(t, bytes);
    }

public:
    /** Bind the packet of a serializer and the output options.
        @param packet Destination of the writing pass, kept alive by the serializer.
        @param options Limits, map order and the resource of the length table.
    */
    pull_encoder(wire::packet& packet, serialize_options const& options)
        : packet_(&packet),
          options_(options),
          lengths_(resource_of(options)),
          frames_(resource_of(options)) {}

    /** Take the state of another encoder.
        @param other Encoder left without a table.
    */
    pull_encoder(pull_encoder&& other) noexcept = default;

    /** An encoder owns its plan and is not copyable. */
    pull_encoder(pull_encoder const&) = delete;
    /** An encoder owns its plan and is not assignable. */
    pull_encoder& operator=(pull_encoder const&) = delete;
    /** An encoder owns its plan and is not assignable. */
    pull_encoder& operator=(pull_encoder&&) = delete;

    /** Start the planning pass: operations count bytes and record lengths. */
    void begin_plan() {
        lengths_.clear();
        frames_.clear();
        failure_.clear();
        key_ = {};
        position_ = next_length_ = total_ = terminators_ = 0;
        planning_ = true;
        planned_ = false;
        done_ = false;
    }

    /** End the planning pass and prepare the writing pass.
        @return Success when the plan holds exactly one complete root, else
        its failure or incomplete_document.
    */
    status end_plan() {
        if (failure_) {
            return failure_;
        }
        if (!planning_ || !done_) {
            return reject(errc::incomplete_document);
        }
        frames_.clear();
        key_ = {};
        position_ = next_length_ = total_ = terminators_ = 0;
        planning_ = false;
        planned_ = true;
        done_ = false;
        if (options_.planned_size != nullptr) {
            *options_.planned_size = lengths_[0];
        }
        return {};
    }

    /** The planned size of the root, valid after end_plan().
        @return The root document's length in bytes, or zero before a plan.
    */
    [[nodiscard]] std::size_t planned_size() const noexcept {
        return planned_ && !lengths_.empty() ? lengths_[0] : 0;
    }

    /** Whether the writing pass completed the root without a failure.
        @return True after the root's end_document() in the writing pass.
    */
    [[nodiscard]] bool done() const noexcept { return done_ && !planning_ && !failure_; }

    /** The sticky failure.
        @return The first error, or a clear code.
    */
    [[nodiscard]] code error() const noexcept { return failure_; }

    /** The output options.
        @return The options given at construction.
    */
    [[nodiscard]] serialize_options const& options() const noexcept { return options_; }

    /** Remember a key; its bytes are written with its value.
        @param name Element name: UTF-8 without 0x00, alive until the value is written.
        @return Success or the failure.
    */
    [[nodiscard]] status key(std::string_view name) {
        if (failure_) {
            return failure_;
        }
        if (frames_.empty() || frames_.top().kind != frame_kind::document ||
            frames_.top().key_pending) {
            return reject(errc::unexpected_key);
        }
        if (name.contains('\0')) {
            return reject(errc::embedded_null);
        }
        if (detail::find_invalid_utf8(name)) {
            return reject(errc::invalid_utf8);
        }
        if (name.size() > options_.limits.max_key_size) {
            return reject(errc::size_limit_exceeded);
        }
        auto& f = frames_.top();
        if (auto ok = elements_left(f); !ok) {
            return ok;
        }
        if (!fits(name.size() + 2)) {
            return reject(errc::document_too_large);
        }
        key_ = name;
        f.key_pending = true;
        ++f.count;
        ++total_;
        return {};
    }

    /** Open a document: the root, or a value.
        @return Success or the failure.
    */
    [[nodiscard]] status begin_document() { return open(frame_kind::document); }

    /** Close the innermost document.
        @return Success or the failure.
    */
    [[nodiscard]] status end_document() { return close(frame_kind::document); }

    /** Open an array.
        @return Success or the failure.
    */
    [[nodiscard]] status begin_array() { return open(frame_kind::array); }

    /** Close the innermost array.
        @return Success or the failure.
    */
    [[nodiscard]] status end_array() { return close(frame_kind::array); }

    /** Write a double, bits preserved.
        @param v Value.
        @return Success or the failure.
    */
    [[nodiscard]] status float64(double v) {
        return u64(element_type::float64, std::bit_cast<std::uint64_t>(v));
    }

    /** Write a UTF-8 string, borrowing its content; embedded zeroes are allowed.
        @param s Content alive until the packet delivers it.
        @return Success or the failure.
    */
    [[nodiscard]] status string(std::string_view s) {
        if (failure_) {
            return failure_;
        }
        if (auto ok = check_text(s); !ok) {
            return ok;
        }
        if (auto ok = begin_value(element_type::string, 4 + s.size() + 1); !ok) {
            return ok;
        }
        emit_le(static_cast<std::uint32_t>(s.size() + 1));
        lend(as_bytes(s));
        emit_le<std::uint8_t>(0);
        return {};
    }

    /** Write binary data, borrowing it.
        @param data Bytes alive until the packet delivers them; for subtype
        0x02 the inner payload, to which the inner length is added.
        @param subtype Any subtype byte.
        @return Success or the failure.
    */
    [[nodiscard]] status binary(byte_view data, std::uint8_t subtype = binary_subtype::generic) {
        if (failure_) {
            return failure_;
        }
        bool const old = subtype == binary_subtype::binary_old;
        if (data.size() > options_.limits.max_binary_size ||
            data.size() > format_max_size - (old ? 4 : 0)) {
            return reject(errc::size_limit_exceeded);
        }
        auto const n = data.size() + (old ? 4 : 0);
        if (auto ok = begin_value(element_type::binary, 5 + n); !ok) {
            return ok;
        }
        emit_le(static_cast<std::uint32_t>(n));
        emit_le(subtype);
        if (old) {
            emit_le(static_cast<std::uint32_t>(data.size()));
        }
        lend(data);
        return {};
    }

    /** Write an ObjectId.
        @param id The 12 bytes.
        @return Success or the failure.
    */
    [[nodiscard]] status object_id(bson::object_id const& id) {
        return fixed(element_type::object_id, id.bytes);
    }

    /** Write a boolean.
        @param b Value.
        @return Success or the failure.
    */
    [[nodiscard]] status boolean(bool b) {
        return fixed(element_type::boolean,
                     std::array<std::byte, 1>{static_cast<std::byte>(b ? 1 : 0)});
    }

    /** Write a UTC datetime.
        @param milliseconds Since the Unix epoch.
        @return Success or the failure.
    */
    [[nodiscard]] status datetime(std::int64_t milliseconds) {
        return u64(element_type::datetime, static_cast<std::uint64_t>(milliseconds));
    }

    /** Write null.
        @return Success or the failure.
    */
    [[nodiscard]] status null() { return fixed(element_type::null, std::array<std::byte, 0>{}); }

    /** Write an int32.
        @param v Value.
        @return Success or the failure.
    */
    [[nodiscard]] status int32(std::int32_t v) {
        std::array<std::byte, 4> bytes{};
        detail::store_le(bytes.data(), static_cast<std::uint32_t>(v));
        return fixed(element_type::int32, bytes);
    }

    /** Write a timestamp.
        @param ts Increment and seconds.
        @return Success or the failure.
    */
    [[nodiscard]] status timestamp(bson::timestamp ts) {
        return u64(element_type::timestamp,
                   (static_cast<std::uint64_t>(ts.seconds) << 32U) | ts.increment);
    }

    /** Write an int64.
        @param v Value.
        @return Success or the failure.
    */
    [[nodiscard]] status int64(std::int64_t v) {
        return u64(element_type::int64, static_cast<std::uint64_t>(v));
    }

    /** Write a decimal128, bytes verbatim.
        @param d Value.
        @return Success or the failure.
    */
    [[nodiscard]] status decimal128(bson::decimal128 const& d) {
        return fixed(element_type::decimal128, d.bytes);
    }
};

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_PULL_ENCODER_HPP
