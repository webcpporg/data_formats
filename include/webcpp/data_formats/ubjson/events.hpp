// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_EVENTS_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/ieee.hpp>
#include <webcpp/data_formats/ubjson/detail/number.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <webcpp/wire/event.hpp>

#include <boost/config.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace webcpp::data_formats::ubjson {

namespace detail {

/** Give a high-precision number its generic kind.

    A complete number with an integral spelling is an `integer` when its
    value lies from -2^64 to 2^64-1, the range of every format's generic
    integers ("-0" is zero), and a `decimal` beyond it. Any other number, and
    a fragment, is `native` with subtype `'H'`. A decimal or native event
    keeps the text and length already in `data` and `count`; an integer has
    neither.
    @param w Generic event holding the text in `data`; its kind and
    subtype are set, and for an integer its sign and argument.
    @param complete Whether `data` is the whole number.
    @param integral Whether the whole number has neither fraction nor exponent.
*/
inline void project_number(wire::event& w, bool complete, bool integral) noexcept {
    w.subtype = 0;
    if (complete && integral) {
        if (auto const value = to_generic_integer(as_text(w.data))) {
            w.kind = wire::event_kind::integer;
            w.negative = value->negative;
            w.argument = value->argument;
            w.data = {};
            w.count.reset();
        } else {
            w.kind = wire::event_kind::decimal;
        }
        return;
    }
    w.kind = wire::event_kind::native;
    w.subtype = static_cast<std::int64_t>(marker::high_precision);
}

}  // namespace detail

/** The native events of the token machine, one per call at most. */
enum class event_kind : std::uint8_t {
    /** Z. */
    null,
    /** T or F; the value is in `integer`. */
    boolean,
    /** i, U, I, l or L; the exact value is in `integer`. */
    integer,
    /** d or D; the raw IEEE bits are in `bits`. */
    floating,
    /** C; the code, at most 127, is in `integer`. */
    character,
    /** A fragment of the UTF-8 payload of S. */
    string,
    /** A fragment of the text of H. */
    high_precision,
    /** A fragment of an object key. */
    key,
    /** [ with its optional type and count. */
    array_begin,
    /** ] of an unsized array, or the implicit end of a counted array. */
    array_end,
    /** { with its optional type and count. */
    object_begin,
    /** } of an unsized object, or the implicit end of a counted object. */
    object_end,
    /** N, a valueless keep-alive byte where the grammar admits it. */
    noop,
};

/** One native event, valid until the producer advances.

    The structure is small and trivially copyable. Payload slices borrow the
    producer's input, or its internal scratch when a fixed payload was split
    across writes. Offsets are absolute in the producer's input.
*/
struct event {
    /** What the event denotes. */
    event_kind kind{};
    /** The value's marker, or the type it would have.

        A typed element, which has none on the wire, carries its container's
        type; a key carries `marker::string`; a container carries `[` or `{`. */
    marker type{};
    /** The optimized type of a container, or `marker::none`. */
    marker element_type{};
    /** Where the value sits in its parent. */
    wire::position where{};
    /** A string, key or number fragment: more fragments of the same value follow. */
    bool partial{};
    /** The value has no marker on the wire: an element of an optimized container or a key. */
    bool typed{};
    /** A container begin or end with a declared count. */
    bool counted{};
    /** A complete high-precision number spelled without fraction or exponent. */
    bool integral{};
    /** Number of open containers around the value. */
    std::uint32_t depth{};
    /** Integer value, boolean (0 or 1) or char code. */
    std::int64_t integer{};
    /** Raw IEEE bits of a floating value: 32 or 64 bits by `type`. */
    std::uint64_t bits{};
    /** Declared count at a container begin (when counted), element or pair count at
        its end, or total payload length of a string, key or number. */
    std::uint64_t length{};
    /** Payload fragment of a string, key or number; fixed payload bytes of a scalar. */
    byte_view data{};
    /** Offset of the first byte of the value: its marker, or its first payload byte
        when typed, or the length marker of a key. */
    std::size_t begin{};
    /** Offset of the first payload byte of the value: after the marker and length,
        or after a container's header. */
    std::size_t payload{};
    /** Offset one past the last byte this event covers. */
    std::size_t end{};

    /** Whether this is the first fragment of a string, key or number.
        @return True for any event that starts its value's payload.
    */
    [[nodiscard]] constexpr bool first() const noexcept { return end - data.size() == payload; }

    /** The value of a floating event.
        @return The IEEE value, widened exactly to double for float32 (a NaN
        keeps its payload).
    */
    [[nodiscard]] double number() const noexcept {
        if (type == marker::float32) {
            return std::bit_cast<double>(detail::widen_binary32(static_cast<std::uint32_t>(bits)));
        }
        return std::bit_cast<double>(bits);
    }

    /** Project onto the shared Wire event.

        Z, T, F, integers, floats, strings, keys and containers map to their
        generic kinds; a container's optimized type becomes `subtype`. C is a
        one-character text. A complete H with an integral spelling is an
        `integer` from -2^64 to 2^64-1 and a `decimal` (its text in `data`)
        beyond; any other H, and every fragment of a fragmented H, is
        `native` with subtype `'H'` and its text in `data`. A no-op is
        `native` with subtype `'N'`; Wire consumers never receive one from a
        cursor.
        @return The generic event, borrowing the same payload.
    */
    [[nodiscard]] BOOST_FORCEINLINE wire::event to_wire() const noexcept {
        wire::event w{};
        w.where = where;
        w.depth = depth;
        w.offset = begin;
        w.partial = partial;
        switch (kind) {
            case event_kind::null: w.kind = wire::event_kind::null; break;
            case event_kind::boolean:
                w.kind = wire::event_kind::boolean;
                w.argument = integer != 0 ? 1 : 0;
                break;
            case event_kind::integer: {
                auto const value = wire::make_integer(integer);
                w.kind = value.kind;
                w.negative = value.negative;
                w.argument = value.argument;
                break;
            }
            case event_kind::floating:
                w.kind = wire::event_kind::floating;
                w.width = type == marker::float32 ? 32 : 64;
                w.argument = bits;
                w.number = number();
                break;
            case event_kind::character:
                w.kind = wire::event_kind::text;
                w.data = data;
                w.count = 1;
                break;
            case event_kind::string:
            case event_kind::key:
                w.kind = wire::event_kind::text;
                w.data = data;
                w.count = length;
                break;
            case event_kind::high_precision:
                w.data = data;
                w.count = length;
                detail::project_number(w, first() && !partial, integral);
                break;
            case event_kind::array_begin:
            case event_kind::object_begin:
                w.kind = kind == event_kind::array_begin ? wire::event_kind::begin_array
                                                         : wire::event_kind::begin_map;
                if (counted) {
                    w.count = length;
                }
                w.subtype = static_cast<std::int64_t>(element_type);
                break;
            case event_kind::array_end: w.kind = wire::event_kind::end_array; break;
            case event_kind::object_end: w.kind = wire::event_kind::end_map; break;
            case event_kind::noop:
                w.kind = wire::event_kind::native;
                w.subtype = static_cast<std::int64_t>(marker::noop);
                break;
        }
        return w;
    }

    /** Convert implicitly, so a native cursor satisfies wire::event_cursor.
        @return to_wire().
    */
    // Implicit on purpose: wire::event_cursor takes current() as a wire::event.
    // NOLINTNEXTLINE(misc-explicit-constructor)
    operator wire::event() const noexcept { return to_wire(); }
};

/** The optional parameters of a container header. */
struct container_header {
    /** The declared element or pair count; required with a type. */
    std::optional<std::uint64_t> count{};
    /** The optimized type of every element, or `marker::none`. */
    marker type = marker::none;
};

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_EVENTS_HPP
