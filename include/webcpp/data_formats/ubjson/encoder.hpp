// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ENCODER_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ENCODER_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/number.hpp>
#include <webcpp/data_formats/ubjson/detail/utf8.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/sink.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <boost/container/small_vector.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::ubjson {

namespace adapters {
template <class Encoder>
struct event_writer;
}  // namespace adapters

namespace detail {

/** A token header assembled before anything is written. */
struct token {
    /** The header bytes: marker, optimized type, count or length. */
    std::array<std::byte, 16> bytes{};
    /** Bytes in use. */
    std::size_t size{};

    /** Append a marker. */
    void put(marker m) noexcept { bytes[size++] = static_cast<std::byte>(m); }

    /** Append the big-endian payload of an integer marker. */
    void put(marker m, std::int64_t value) noexcept {
        auto const n = payload_size(m);
        auto const u = static_cast<std::uint64_t>(value);
        for (std::size_t i = 0; i < n; ++i) {
            bytes[size++] = static_cast<std::byte>(u >> (8 * (n - 1 - i)));
        }
    }

    /** Append the low n bytes of raw bits, big-endian. */
    void put_bits(std::size_t n, std::uint64_t bits) noexcept {
        for (std::size_t i = 0; i < n; ++i) {
            bytes[size++] = static_cast<std::byte>(bits >> (8 * (n - 1 - i)));
        }
    }

    /** A length or count with the smallest marker: U, I, l, then L. */
    void length(std::uint64_t n) noexcept {
        auto m = marker::int64;
        if (n <= 255) {
            m = marker::uint8;
        } else if (n <= 32767) {
            m = marker::int16;
        } else if (n <= 2147483647) {
            m = marker::int32;
        }
        put(m);
        put(m, static_cast<std::int64_t>(n));
    }

    /** The assembled header. */
    [[nodiscard]] byte_view view() const noexcept { return {bytes.data(), size}; }
};

}  // namespace detail

/** A push encoder that validates the operation sequence and writes UBJSON Draft 12.

    Exactly one root is written. The encoder validates each operation
    before writing any part of its token. A key outside an
    object, a value where a key is required, more or fewer elements than a
    counted container declared, a closing call of the wrong kind or with a
    pending value, a second root, invalid UTF-8, an invalid number text and
    an exhausted budget are refused, never repaired. The first failure is
    kept until reset(), and every later call reports it.

    Integers use the smallest marker by default (U for 0 to 255, i for -128
    to -1, then I, l and L); an unsigned value above the int64 range is
    written as H with its exact decimal spelling. Lengths and counts use U,
    I, l and L. Containers are unsized by default; a caller that declares a
    count gets a counted container, and one that also declares a type gets
    an optimized container whose elements are written without markers and
    must all have that type.

    A span_sink or count_sink that lacks room for the whole token retains
    only the bytes of earlier calls. Other sinks can refuse a payload after
    accepting the header. With a borrowing sink, string, key and binary
    payloads from direct calls are lent. Keep them alive until the sink has
    delivered them. High-precision text and transient events forwarded by
    adapters::event_writer are copied during the call.
    @tparam Sink A wire::byte_sink, held by value; use sink() to reach it.
*/
template <class Sink>
    requires byte_sink<Sink>
class encoder {
public:
    /** The result of every operation: success, or the sticky error. */
    using result_type = boost::system::result<void>;

private:
    friend struct adapters::event_writer<encoder>;

    struct frame {
        std::uint64_t remaining{};
        marker kind{};
        marker type{};
        bool counted{};
        bool awaiting_value{};
    };

    Sink sink_;
    encode_options options_;
    boost::container::small_vector<frame, 16> frames_;
    std::size_t written_{};
    boost::system::error_code error_;
    bool started_{};
    bool done_{};

    result_type fail(errc why) {
        error_ = make_error_code(why);
        return error_;
    }

    /** Check that a value may start here; omit is set when the parent is typed.
        @param m In: the natural marker; out: the marker actually used.
        @param integer The value of an integer, to check against a typed parent.
    */
    result_type admit(marker& m, bool& omit, std::int64_t const* integer = nullptr) {
        if (error_) {
            return error_;
        }
        omit = false;
        if (frames_.empty()) {
            if (started_) {
                return fail(errc::trailing_data);
            }
            return {};
        }
        auto const& f = frames_.back();
        if (f.kind == marker::object_begin && !f.awaiting_value) {
            return fail(errc::key_expected);
        }
        if (f.counted && f.remaining == 0) {
            return fail(errc::count_mismatch);
        }
        if (f.type == marker::none) {
            return {};
        }
        if (integer != nullptr) {
            if (!is_integer_marker(f.type)) {
                return fail(errc::type_mismatch);
            }
            if (!integer_fits(f.type, *integer)) {
                return fail(errc::integer_overflow);
            }
            m = f.type;
        } else if (m != f.type) {
            return fail(errc::type_mismatch);
        }
        omit = true;
        return {};
    }

    void complete_value() noexcept {
        started_ = true;
        if (frames_.empty()) {
            done_ = true;
            return;
        }
        auto& f = frames_.back();
        f.awaiting_value = false;
        if (f.counted) {
            --f.remaining;
        }
    }

    bool budget(std::size_t n) noexcept {
        if (n > options_.max_output_size - written_) {
            error_ = make_error_code(errc::output_limit_exceeded);
            return false;
        }
        return true;
    }

    bool put(byte_view bytes) {
        if (bytes.empty()) {
            return true;
        }
        boost::system::error_code ec;
        sink_.write(bytes, ec);
        if (ec) {
            error_ = ec;
            return false;
        }
        written_ += bytes.size();
        return true;
    }

    bool lend(byte_view bytes) {
        if (bytes.empty()) {
            return true;
        }
        boost::system::error_code ec;
        if constexpr (wire::borrowing_sink<Sink>) {
            sink_.write_borrowed(bytes, ec);
        } else {
            sink_.write(bytes, ec);
        }
        if (ec) {
            error_ = ec;
            return false;
        }
        written_ += bytes.size();
        return true;
    }

    // Check the budget before adding the two sizes. A single span already
    // has an atomic write, but a header and payload must fit together.
    bool write_token(detail::token const& head, byte_view payload, bool copy = false) {
        if (!budget(head.size)) {
            return false;
        }
        if (payload.empty()) {
            return put(head.view());
        }
        if (payload.size() > options_.max_output_size - written_ - head.size) {
            error_ = make_error_code(errc::output_limit_exceeded);
            return false;
        }
        wire::check_capacity(sink_, head.size + payload.size(), error_);
        return !error_ && put(head.view()) && (copy ? put(payload) : lend(payload));
    }

    /** Write a value, lending stable payloads and copying transient ones. */
    result_type finish(detail::token const& head, byte_view payload = {}, bool copy = false) {
        if (!write_token(head, payload, copy)) {
            return error_;
        }
        complete_value();
        return {};
    }

    /** Write S or H. H text is short and often transient (the spelling of
        an integer, a generic decimal event), so it is copied, never lent. */
    result_type write_text(marker m, std::string_view value, bool copy = false) {
        bool omit{};
        if (auto r = admit(m, omit); !r) {
            return r;
        }
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (value.size() > static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
            return fail(errc::size_limit_exceeded);
        }
        detail::token head;
        if (!omit) {
            head.put(m);
        }
        head.length(value.size());
        return finish(head, as_bytes(value), copy || m == marker::high_precision);
    }

    result_type put_string(std::string_view value, bool copy) {
        if (error_) {
            return error_;
        }
        if (detail::check_utf8(as_bytes(value)) != detail::no_error) {
            return fail(errc::invalid_utf8);
        }
        return write_text(marker::string, value, copy);
    }

    result_type put_key(std::string_view value, bool copy) {
        if (error_) {
            return error_;
        }
        if (frames_.empty() || frames_.back().kind != marker::object_begin ||
            frames_.back().awaiting_value) {
            return fail(errc::unexpected_key);
        }
        if (frames_.back().counted && frames_.back().remaining == 0) {
            return fail(errc::count_mismatch);
        }
        if (detail::check_utf8(as_bytes(value)) != detail::no_error) {
            return fail(errc::invalid_utf8);
        }
        detail::token head;
        head.length(value.size());
        if (!write_token(head, as_bytes(value), copy)) {
            return error_;
        }
        frames_.back().awaiting_value = true;
        return {};
    }

    result_type put_binary(byte_view bytes, bool copy) {
        return open(marker::array_begin, {bytes.size(), marker::uint8}, bytes, copy);
    }

    result_type scalar(marker m, std::uint64_t bits, std::int64_t const* integer = nullptr) {
        bool omit{};
        if (auto r = admit(m, omit, integer); !r) {
            return r;
        }
        detail::token head;
        if (!omit) {
            head.put(m);
        }
        if (integer != nullptr) {
            head.put(m, *integer);
        } else {
            head.put_bits(payload_size(m), bits);
        }
        return finish(head);
    }

    result_type write_float(bool finite, marker m, std::uint64_t bits) {
        if (error_) {
            return error_;
        }
        if (!finite) {
            switch (options_.non_finite) {
                case non_finite::reject: return fail(errc::unsupported_value);
                case non_finite::null:
                    if (!frames_.empty() && frames_.back().type != marker::none &&
                        frames_.back().type != marker::null) {
                        return fail(errc::unsupported_value);
                    }
                    return null();
                case non_finite::preserve: break;
            }
        }
        return scalar(m, bits);
    }

    result_type open(marker m, container_header const& h, std::optional<byte_view> binary = {},
                     bool copy = false) {
        if (error_) {
            return error_;
        }
        if (h.type != marker::none) {
            if (!h.count) {
                return fail(errc::missing_count);
            }
            if (!is_value_marker(h.type)) {
                return fail(errc::invalid_container_type);
            }
        }
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        constexpr auto top = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
        if (h.count && *h.count > top) {
            return fail(errc::size_limit_exceeded);
        }
        if (frames_.size() >= options_.max_depth) {
            return fail(errc::depth_limit_exceeded);
        }
        bool omit{};
        if (auto r = admit(m, omit); !r) {
            return r;
        }
        detail::token head;
        if (!omit) {
            head.put(m);
        }
        if (h.type != marker::none) {
            head.put(marker::type);
            head.put(h.type);
        }
        if (h.count) {
            head.put(marker::count);
            head.length(*h.count);
        }
        if (binary) {
            return finish(head, *binary, copy);
        }
        if (!budget(head.size)) {
            return error_;
        }
        if (!push({h.count.value_or(0), m, h.type, h.count.has_value(), false})) {
            return fail(errc::allocation_failure);
        }
        if (!put(head.view())) {
            frames_.pop_back();
            return error_;
        }
        started_ = true;
        return {};
    }

    /** Open a frame; false when storage cannot grow. */
    bool push(frame const& f) {
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
        try {
            frames_.push_back(f);
        } catch (std::bad_alloc const&) {
            return false;
        }
#else
        frames_.push_back(f);
#endif
        return true;
    }

    result_type close(marker kind) {
        if (error_) {
            return error_;
        }
        if (frames_.empty() || frames_.back().kind != kind) {
            return fail(errc::unexpected_close);
        }
        auto const& f = frames_.back();
        if (f.awaiting_value) {
            return fail(errc::missing_value);
        }
        if (f.counted && f.remaining != 0) {
            return fail(errc::count_mismatch);
        }
        if (!f.counted) {
            if (!budget(1)) {
                return error_;
            }
            detail::token end;
            end.put(kind == marker::array_begin ? marker::array_end : marker::object_end);
            if (!put(end.view())) {
                return error_;
            }
        }
        frames_.pop_back();
        complete_value();
        return {};
    }

public:
    /** Bind a sink and options.
        @param sink Destination, held by value.
        @param options Budgets and the non-finite policy.
    */
    explicit encoder(Sink sink, encode_options const& options = {})
        : sink_(std::move(sink)), options_(options) {}

    /** The sink.
        @return A reference valid for the encoder's lifetime.
    */
    [[nodiscard]] Sink& sink() noexcept { return sink_; }

    /** The sink.
        @return A reference valid for the encoder's lifetime.
    */
    [[nodiscard]] Sink const& sink() const noexcept { return sink_; }

    /** Whether the root is complete.
        @return True after the last token of the root.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The sticky failure.
        @return The first error, or success.
    */
    [[nodiscard]] boost::system::error_code error() const noexcept { return error_; }

    /** Bytes accepted by the sink for this root.
        @return The output size so far.
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return written_; }

    /** Number of open containers.
        @return The nesting depth.
    */
    [[nodiscard]] std::size_t depth() const noexcept { return frames_.size(); }

    /** Whether the next value-like call must be key() or end_object().

        Generic event forwarding delivers keys as text; a writer uses this to
        choose between key() and string().
        @return True inside an object that has no pending key.
    */
    [[nodiscard]] bool expects_key() const noexcept {
        return !frames_.empty() && frames_.back().kind == marker::object_begin &&
               !frames_.back().awaiting_value;
    }

    /** Inspect the current container's type.
        @return The mandatory value marker of an optimized container, or marker::none.
    */
    [[nodiscard]] marker element_type() const noexcept {
        return frames_.empty() || expects_key() ? marker::none : frames_.back().type;
    }

    /** Forget the root and the failure, keeping the sink and the options. */
    void reset() noexcept {
        frames_.clear();
        written_ = 0;
        error_.clear();
        started_ = done_ = false;
    }

    /** Write Z.
        @return Success or the sticky failure.
    */
    result_type null() { return scalar(marker::null, 0); }

    /** Write T or F.
        @param value The boolean.
        @return Success or the sticky failure.
    */
    result_type boolean(bool value) {
        return scalar(value ? marker::boolean_true : marker::boolean_false, 0);
    }

    /** Write an integer with the smallest marker, or with the type of an
        optimized parent.

        An unsigned value above the int64 range is written as H with its
        exact decimal spelling.
        @tparam T An integer type other than bool and the character types.
        @param value Exact value.
        @return Success, integer_overflow when a typed parent cannot hold it,
        or the sticky failure.
    */
    template <integer_target T>
    result_type integer(T value) {
        if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(std::int64_t)) {
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            if (value > static_cast<T>((std::numeric_limits<std::int64_t>::max)())) {
                if (error_) {
                    return error_;
                }
                if (!frames_.empty() && is_integer_marker(frames_.back().type)) {
                    return fail(errc::integer_overflow);
                }
                std::array<char, 20> digits{};
                auto const n =
                    detail::spell_unsigned(static_cast<std::uint64_t>(value), digits.data());
                return write_text(marker::high_precision, std::string_view(digits.data(), n));
            }
        }
        // T is an integer type, std::int8_t among them: its value widens, never a character.
        // NOLINTNEXTLINE(bugprone-signed-char-misuse,cert-str34-c)
        auto const v = static_cast<std::int64_t>(value);
        return scalar(minimal_integer_marker(v), 0, &v);
    }

    /** Write an integer with an explicit marker, for exact re-encoding.
        @param value Exact value.
        @param m One of i, U, I, l and L that holds the value.
        @return Success, invalid_argument for another marker, integer_overflow
        when the marker cannot hold the value, or the sticky failure.
    */
    result_type integer(std::int64_t value, marker m) {
        if (error_) {
            return error_;
        }
        if (!is_integer_marker(m)) {
            return fail(errc::invalid_argument);
        }
        if (!integer_fits(m, value)) {
            return fail(errc::integer_overflow);
        }
        bool omit{};
        auto used = m;
        if (auto r = admit(used, omit); !r) {
            return r;
        }
        detail::token head;
        if (!omit) {
            head.put(m);
        }
        head.put(m, value);
        return finish(head);
    }

    /** Write a binary32 value with d, keeping its bits.
        @param value The value.
        @return Success, unsupported_value for a refused non-finite value, or
        the sticky failure.
    */
    result_type float32(float value) {
        return write_float(std::isfinite(value), marker::float32,
                           std::bit_cast<std::uint32_t>(value));
    }

    /** Write a binary64 value with D, keeping its bits.
        @param value The value.
        @return Success, unsupported_value for a refused non-finite value, or
        the sticky failure.
    */
    result_type float64(double value) {
        return write_float(std::isfinite(value), marker::float64,
                           std::bit_cast<std::uint64_t>(value));
    }

    /** Write raw IEEE bits with d (width 32) or D (width 64).
        @param width 32 or 64.
        @param bits The bits, in the low 32 bits for width 32.
        @return Success, invalid_argument for another width, or as float32 and float64.
    */
    result_type floating(std::uint8_t width, std::uint64_t bits) {
        if (error_) {
            return error_;
        }
        if (width == 32) {
            return float32(std::bit_cast<float>(static_cast<std::uint32_t>(bits)));
        }
        if (width == 64) {
            return float64(std::bit_cast<double>(bits));
        }
        return fail(errc::invalid_argument);
    }

    /** Write H with the exact text of a JSON number.
        @param text A number accepted by the JSON grammar.
        @return Success, invalid_number, or the sticky failure.
    */
    result_type high_precision(std::string_view text) {
        if (error_) {
            return error_;
        }
        if (detail::check_number(text) != detail::no_error) {
            return fail(errc::invalid_number);
        }
        return write_text(marker::high_precision, text);
    }

    /** Write C.
        @param value A character from 0 to 127.
        @return Success, invalid_char, or the sticky failure.
    */
    result_type character(char value) {
        if (error_) {
            return error_;
        }
        auto const c = static_cast<unsigned char>(value);
        if (c > 127) {
            return fail(errc::invalid_char);
        }
        return scalar(marker::character, c);
    }

    /** Write S with UTF-8 text.
        @param value Well-formed UTF-8.
        @return Success, invalid_utf8, or the sticky failure.
    */
    result_type string(std::string_view value) { return put_string(value, false); }

    /** Write an object key: a length and UTF-8 text, never an S marker.
        @param value Well-formed UTF-8.
        @return Success, unexpected_key outside an object or where a value is
        required, count_mismatch after the declared pairs, invalid_utf8, or
        the sticky failure.
    */
    result_type key(std::string_view value) { return put_key(value, false); }

    /** Open an array.
        @param header Optional count, and optional type (which requires the count).
        @return Success, missing_count, invalid_container_type,
        depth_limit_exceeded, or the sticky failure.
    */
    result_type begin_array(container_header const& header = {}) {
        return open(marker::array_begin, header);
    }

    /** Close the innermost array: `]` when unsized, nothing when counted.
        @return Success, unexpected_close, count_mismatch, or the sticky failure.
    */
    result_type end_array() { return close(marker::array_begin); }

    /** Open an object.
        @param header Optional count, and optional type (which requires the count).
        @return Success, missing_count, invalid_container_type,
        depth_limit_exceeded, or the sticky failure.
    */
    result_type begin_object(container_header const& header = {}) {
        return open(marker::object_begin, header);
    }

    /** Close the innermost object: `}` when unsized, nothing when counted.
        @return Success, unexpected_close, missing_value, count_mismatch, or
        the sticky failure.
    */
    result_type end_object() { return close(marker::object_begin); }

    /** Write a complete optimized uint8 array, `[$U#n` and the bytes: the
        Draft 12 representation of binary data.
        @param bytes Element bytes.
        @return Success or the sticky failure.
    */
    result_type uint8_array(byte_view bytes) { return put_binary(bytes, false); }

    /** Write N, a valueless keep-alive byte, where decoders skip it: before
        and after the root and at any position of an unoptimized container
        that still expects an element, a key or a value.

        A decoder ends a counted container right after its last element, so an
        N there would belong to the parent; it is refused.
        @return Success, invalid_state inside an optimized container or after
        the last element of a counted one, or the sticky failure.
    */
    result_type noop() {
        if (error_) {
            return error_;
        }
        if (!frames_.empty() && (frames_.back().type != marker::none ||
                                 (frames_.back().counted && frames_.back().remaining == 0))) {
            return fail(errc::invalid_state);
        }
        if (!budget(1)) {
            return error_;
        }
        detail::token n;
        n.put(marker::noop);
        if (!put(n.view())) {
            return error_;
        }
        return {};
    }
};

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ENCODER_HPP
