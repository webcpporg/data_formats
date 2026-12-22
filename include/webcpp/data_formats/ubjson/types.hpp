// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_TYPES_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_TYPES_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/wire/bytes.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <type_traits>

namespace webcpp::data_formats::ubjson {

/** View characters as octets without copying: webcpp::wire::as_bytes. */
using wire::as_bytes;
/** View octets as characters without copying or validating: webcpp::wire::as_text. */
using wire::as_text;
/** Borrowed read-only octets: webcpp::wire::byte_view. */
using wire::byte_view;

/** The one-byte ASCII markers of UBJSON Draft 12.

    Every other byte is invalid where a marker is expected. Draft 8 markers
    and the BJData extensions are not part of the grammar.
*/
enum class marker : std::uint8_t {
    /** No marker: an untyped container, or no value yet. */
    none = 0,
    /** Z, null. */
    null = 0x5a,
    /** N, no-op: a valueless keep-alive byte. */
    noop = 0x4e,
    /** T, true. */
    boolean_true = 0x54,
    /** F, false. */
    boolean_false = 0x46,
    /** i, int8. */
    int8 = 0x69,
    /** U, uint8. */
    uint8 = 0x55,
    /** I, int16 big-endian. */
    int16 = 0x49,
    /** l, int32 big-endian. */
    int32 = 0x6c,
    /** L, int64 big-endian. */
    int64 = 0x4c,
    /** d, IEEE binary32 big-endian. */
    float32 = 0x64,
    /** D, IEEE binary64 big-endian. */
    float64 = 0x44,
    /** H, high-precision number: a length and the text of a JSON number. */
    high_precision = 0x48,
    /** C, char: one byte from 0 to 127. */
    character = 0x43,
    /** S, string: a length and UTF-8 text. */
    string = 0x53,
    /** [, array start. */
    array_begin = 0x5b,
    /** ], array end. */
    array_end = 0x5d,
    /** {, object start. */
    object_begin = 0x7b,
    /** }, object end. */
    object_end = 0x7d,
    /** $, the optimized type parameter of a container. */
    type = 0x24,
    /** #, the count parameter of a container. */
    count = 0x23,
};

/** The data model kind of a value. */
enum class kind : std::uint8_t {
    /** Z. */
    null,
    /** T or F. */
    boolean,
    /** i, U, I, l or L. */
    integer,
    /** d or D. */
    floating,
    /** H: the exact text of a JSON number. */
    high_precision,
    /** C: one ASCII character. */
    character,
    /** S: UTF-8 text. */
    string,
    /** An array, `[` to `]` or counted. */
    array,
    /** An object, `{` to `}` or counted. */
    object,
};

/** Size of a payload that is not fixed by its marker. */
inline constexpr std::size_t variable_size = static_cast<std::size_t>(-1);

/** Check for a marker that introduces a length or a count.
    @param m Marker.
    @return True for i, U, I, l and L.
*/
[[nodiscard]] constexpr bool is_integer_marker(marker m) noexcept {
    return m == marker::int8 || m == marker::uint8 || m == marker::int16 || m == marker::int32 ||
           m == marker::int64;
}

/** Check for a marker that starts a value: the value and container types.

    The same set is valid as an optimized container type; no-op is not.
    @param m Marker.
    @return True for Z T F i U I l L d D H C S [ and {.
*/
[[nodiscard]] constexpr bool is_value_marker(marker m) noexcept {
    switch (m) {
        case marker::null:
        case marker::boolean_true:
        case marker::boolean_false:
        case marker::int8:
        case marker::uint8:
        case marker::int16:
        case marker::int32:
        case marker::int64:
        case marker::float32:
        case marker::float64:
        case marker::high_precision:
        case marker::character:
        case marker::string:
        case marker::array_begin:
        case marker::object_begin: return true;
        default: return false;
    }
}

/** The payload size a marker fixes.
    @param m A value marker.
    @return 0 for Z T F, 1 for i U C, 2 for I, 4 for l d, 8 for L D, else variable_size.
*/
[[nodiscard]] constexpr std::size_t payload_size(marker m) noexcept {
    switch (m) {
        case marker::null:
        case marker::boolean_true:
        case marker::boolean_false: return 0;
        case marker::int8:
        case marker::uint8:
        case marker::character: return 1;
        case marker::int16: return 2;
        case marker::int32:
        case marker::float32: return 4;
        case marker::int64:
        case marker::float64: return 8;
        default: return variable_size;
    }
}

/** The data model kind of a value marker.
    @param m A value marker.
    @return Its kind; null for a marker that starts no value.
*/
[[nodiscard]] constexpr ubjson::kind kind_of(marker m) noexcept {
    switch (m) {
        case marker::boolean_true:
        case marker::boolean_false: return kind::boolean;
        case marker::int8:
        case marker::uint8:
        case marker::int16:
        case marker::int32:
        case marker::int64: return kind::integer;
        case marker::float32:
        case marker::float64: return kind::floating;
        case marker::high_precision: return kind::high_precision;
        case marker::character: return kind::character;
        case marker::string: return kind::string;
        case marker::array_begin: return kind::array;
        case marker::object_begin: return kind::object;
        default: return kind::null;
    }
}

/** The smallest integer marker that holds a value: U for 0 to 255, i for -128
    to -1, then I, l and L.
    @param value Exact value.
    @return The canonical marker.
*/
[[nodiscard]] constexpr marker minimal_integer_marker(std::int64_t value) noexcept {
    if (value >= 0 && value <= 255) {
        return marker::uint8;
    }
    if (value >= -128 && value < 0) {
        return marker::int8;
    }
    if (value >= -32768 && value <= 32767) {
        return marker::int16;
    }
    if (value >= -2147483648LL && value <= 2147483647LL) {
        return marker::int32;
    }
    return marker::int64;
}

/** Check that an integer marker can hold a value.
    @param m An integer marker.
    @param value Exact value.
    @return True when the value is within the marker's range.
*/
[[nodiscard]] constexpr bool integer_fits(marker m, std::int64_t value) noexcept {
    switch (m) {
        case marker::int8: return value >= -128 && value <= 127;
        case marker::uint8: return value >= 0 && value <= 255;
        case marker::int16: return value >= -32768 && value <= 32767;
        case marker::int32: return value >= -2147483648LL && value <= 2147483647LL;
        case marker::int64: return true;
        default: return false;
    }
}

/** Half-open interval of absolute input offsets. */
struct source_range {
    /** First byte. */
    std::size_t begin{};
    /** One past the last byte. */
    std::size_t end{};
    /** Compare both boundaries.
        @return True for identical intervals.
    */
    friend constexpr bool operator==(source_range, source_range) = default;
};

/** A contiguous, sized range of std::byte whose storage outlives the range object.

    Views and cursors borrow such input. A temporary owning container is
    rejected, so a borrowed handle never outlives its bytes by construction.
    @tparam R Range type.
*/
template <class R>
concept stable_byte_range =
    std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
    std::ranges::borrowed_range<R> &&
    std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, std::byte>;

/** An integral type of at most 64 bits for a UBJSON integer.

    Booleans and character types need an explicit mapping by the application.
    Wider extended integers are excluded: no UBJSON integer marker holds them
    and converting them through 64 bits would truncate.
    @tparam T Requested type.
*/
template <class T>
concept integer_target =
    std::integral<T> && std::same_as<T, std::remove_cv_t<T>> && !std::same_as<T, bool> &&
    !std::same_as<T, char> && !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> &&
    !std::same_as<T, char16_t> && !std::same_as<T, char32_t> && sizeof(T) <= 8;

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_TYPES_HPP
