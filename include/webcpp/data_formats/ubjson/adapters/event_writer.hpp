// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_EVENT_WRITER_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_EVENT_WRITER_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/number.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/error.hpp>

#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::ubjson::adapters {

/** Write generic events into a UBJSON encoder, for wire::forward.

    It declares the operations UBJSON represents exactly: arrays and maps
    with a declared count (counted containers) or without one (unsized
    containers), null, booleans, integers of any sign and 64-bit argument
    (the smallest marker, or H with the exact decimal spelling beyond the
    int64 range), decimal integers (H), floats of width 32 and 64 with their
    bits (d and D), complete text (S, or a key at a key position), complete
    byte strings (the optimized uint8 array `[$U#n`), and native events with
    subtype `H` (H with the same spelling) or `N` (a no-op byte).

    wire::forward therefore refuses, with wire::errc::unsupported_value and
    without writing, undefined, tags, extensions and every partial fragment.
    The writer itself refuses with wire::errc::unsupported_value, writing
    nothing, a float of another width, a native event of another subtype,
    and anything but text or a closing event where an object expects a key
    (UBJSON keys are strings). The encoder checks the sequence, counts, text
    and numbers and keeps its UBJSON codes. Event payloads are consumed
    during the call, even if the sink supports borrowing stable bytes.

    Forwarding the events of a UBJSON cursor reproduces its input byte for
    byte when the input uses the forms this writer gives to scalars and
    optimized or plain containers. Scalar integers use the smallest marker
    unless an optimized parent fixes the width. C becomes S outside a typed
    container. An integral H can lose its original spelling.
    @tparam Encoder A ubjson::encoder.
*/
template <class Encoder>
struct event_writer {
    /** The encoder's result type. */
    using result_type = Encoder::result_type;

    /** The borrowed encoder. */
    Encoder& out;

    /** Open an array.
        @param count Declared count, or nothing for an unsized array.
        @param subtype The optimized value marker, or zero for an untyped container.
        @return The encoder's result.
    */
    result_type begin_array(std::optional<std::uint64_t> count, std::int64_t subtype = 0) {
        if (out.expects_key() || !std::in_range<std::uint8_t>(subtype) ||
            (subtype != 0 && (!count || !is_value_marker(static_cast<marker>(subtype))))) {
            return refuse();
        }
        return out.begin_array({count, static_cast<marker>(subtype)});
    }

    /** Close an array.
        @return The encoder's result.
    */
    result_type end_array() { return out.end_array(); }

    /** Open an object.
        @param count Declared pair count, or nothing for an unsized object.
        @param subtype The optimized value marker, or zero for an untyped container.
        @return The encoder's result.
    */
    result_type begin_map(std::optional<std::uint64_t> count, std::int64_t subtype = 0) {
        if (out.expects_key() || !std::in_range<std::uint8_t>(subtype) ||
            (subtype != 0 && (!count || !is_value_marker(static_cast<marker>(subtype))))) {
            return refuse();
        }
        return out.begin_object({count, static_cast<marker>(subtype)});
    }

    /** Close an object.
        @return The encoder's result.
    */
    result_type end_map() { return out.end_object(); }

    /** Write Z.
        @return The encoder's result.
    */
    result_type null() {
        if (out.expects_key()) {
            return refuse();
        }
        return out.null();
    }

    /** Write T or F.
        @param value The boolean.
        @return The encoder's result.
    */
    result_type boolean(bool value) {
        if (out.expects_key()) {
            return refuse();
        }
        return out.boolean(value);
    }

    /** Write the integer argument, or -1 - argument when negative.

        Values in the int64 range take the smallest marker; others take H
        with their exact decimal spelling, down to -2^64.
        @param negative Sign.
        @param argument Magnitude argument of the generic event.
        @return The encoder's result.
    */
    result_type integer(bool negative, std::uint64_t argument) {
        if (out.expects_key()) {
            return refuse();
        }
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        constexpr auto top = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
        if (out.element_type() == marker::high_precision) {
            if (!negative || argument <= top) {
                std::array<char, 24> digits{};
                digits[0] = '-';
                auto const start = negative ? 0U : 1U;
                auto const length = ubjson::detail::spell_unsigned(
                    negative ? argument + 1 : argument, digits.data() + 1);
                return out.high_precision(
                    std::string_view(digits.data() + start, length + 1 - start));
            }
        }
        if (!negative) {
            return out.integer(argument);
        }
        if (argument <= top) {
            return out.integer(-static_cast<std::int64_t>(argument) - 1);
        }
        // -1 - argument is below the int64 range: spell -(argument + 1).
        std::array<char, 24> text{};
        text[0] = '-';
        auto const n = ubjson::detail::spell_unsigned(argument, text.data() + 1);
        std::size_t i = n;
        for (; i > 0 && text[i] == '9'; --i) {
            text[i] = '0';
        }
        if (i > 0) {
            ++text[i];
            return out.high_precision(std::string_view(text.data(), n + 1));
        }
        // Every digit carried: argument + 1 is 1 followed by n zeros.
        text[1] = '1';
        for (std::size_t k = 0; k < n; ++k) {
            text[2 + k] = '0';
        }
        return out.high_precision(std::string_view(text.data(), n + 2));
    }

    /** Write an integer beyond 64 bits from its decimal spelling as H.
        @param text Decimal digits with an optional minus sign.
        @return The encoder's result.
    */
    result_type decimal(std::string_view text) {
        if (out.expects_key()) {
            return refuse();
        }
        return out.high_precision(text);
    }

    /** Write d or D from raw bits.
        @param width 32 or 64; any other width is refused.
        @param bits The IEEE bits.
        @return The encoder's result.
    */
    result_type floating(std::uint8_t width, std::uint64_t bits) {
        if (out.expects_key() || (width != 32 && width != 64)) {
            return refuse();
        }
        return out.floating(width, bits);
    }

    /** Write a key where the object expects one, otherwise S.
        @param value Complete UTF-8 text.
        @return The encoder's result.
    */
    result_type text(std::string_view value) {
        if (out.element_type() == marker::character) {
            return value.size() == 1 ? out.character(value.front()) : refuse();
        }
        return out.expects_key() ? out.put_key(value, true) : out.put_string(value, true);
    }

    /** Write a complete byte string as the optimized uint8 array `[$U#n`.
        @param value Octets.
        @return The encoder's result.
    */
    result_type bytes(wire::byte_view value) {
        if (out.expects_key()) {
            return refuse();
        }
        return out.put_binary(value, true);
    }

    /** Write H from a native high-precision event, or N from a native no-op.
        @param subtype `H` or `N`; anything else is refused.
        @param encoding The number text for `H`.
        @return The encoder's result.
    */
    result_type native(std::int64_t subtype, wire::byte_view encoding) {
        if (subtype == static_cast<std::int64_t>(marker::noop)) {
            return out.noop();
        }
        if (subtype != static_cast<std::int64_t>(marker::high_precision) || out.expects_key()) {
            return refuse();
        }
        return out.high_precision(wire::as_text(encoding));
    }

    /** The error code of a failed result.
        @param result A failed result.
        @return Its code.
    */
    [[nodiscard]] boost::system::error_code error_of(result_type const& result) const {
        return result.error();
    }

private:
    static result_type refuse() { return wire::make_error_code(wire::errc::unsupported_value); }
};

}  // namespace webcpp::data_formats::ubjson::adapters

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_EVENT_WRITER_HPP
