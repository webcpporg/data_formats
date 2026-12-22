// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_TYPES_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_TYPES_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/wire/bytes.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::message_pack {

#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
namespace detail {
/** Detect a refusing resource before a checked iterator proxy is needed. */
inline void probe_proxy(std::pmr::memory_resource* resource) {
    // MSVC allocates this block inside noexcept vector constructors and moves.
    // A refusal here still reaches the operation's allocation error handler.
    using proxy = std::_Container_proxy;
    auto* const block = resource->allocate(sizeof(proxy), alignof(proxy));
    resource->deallocate(block, sizeof(proxy), alignof(proxy));
}
}  // namespace detail
#endif

/** Borrowed read-only octets, the same type as webcpp::wire::byte_view. */
using wire::byte_view;

/** Writable caller storage. */
using buffer = std::span<std::byte>;

/** Borrow the characters of a string as octets without copying.
    @param text Characters kept alive by the caller, including embedded zeroes.
    @return The same storage as bytes.
*/
[[nodiscard]] inline byte_view as_bytes(std::string_view text) noexcept {
    return wire::as_bytes(text);
}

/** Borrow a character array as octets, excluding only a final terminator.
    @tparam N Array extent, including any terminator.
    @param text Characters whose embedded zeroes are kept.
    @return The same storage as bytes.
*/
template <std::size_t N>
// A string literal's array keeps its length, embedded zeroes included, in its type.
// NOLINTNEXTLINE(modernize-avoid-c-arrays)
[[nodiscard]] byte_view as_bytes(char const (&text)[N]) noexcept {
    return wire::as_bytes(std::string_view(text, N - (text[N - 1] == '\0' ? 1 : 0)));
}

/** Borrow octets as characters without decoding or validating them.
    @param bytes Octets kept alive by the caller.
    @return The same storage as characters.
*/
[[nodiscard]] inline std::string_view as_text(byte_view bytes) noexcept {
    return wire::as_text(bytes);
}

/** A contiguous, sized range of bytes that a view or cursor may borrow.

    Owning temporaries are rejected: the caller keeps the storage alive and
    unchanged for as long as any view, cursor or event refers to it.
    @tparam R Candidate range type.
*/
template <class R>
concept stable_byte_range =
    std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
    std::ranges::borrowed_range<R> &&
    std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, std::byte>;

/** The types of the MessagePack type system. */
enum class kind : std::uint8_t {
    /** Nil. */
    nil,
    /** True or false. */
    boolean,
    /** An integer from -(2^63) to 2^64-1. */
    integer,
    /** An IEEE 754 binary32 or binary64 value. */
    floating,
    /** A string of bytes meant as UTF-8 text. */
    str,
    /** A string of bytes. */
    bin,
    /** An extension: a signed 8-bit type and opaque bytes. */
    ext,
    /** A sequence of values. */
    array,
    /** A sequence of key and value pairs; keys are values of any kind. */
    map,
};

/** Every wire format of the specification, one per marker family member.

    The format names the exact encoding of a token, so a consumer can see a
    non-minimal width and an encoder can reproduce it.
*/
enum class format : std::uint8_t {
    /** 0x00 to 0x7f: an integer from 0 to 127 in the marker. */
    positive_fixint,
    /** 0xe0 to 0xff: an integer from -32 to -1 in the marker. */
    negative_fixint,
    /** 0xcc: an unsigned 8-bit integer. */
    uint8,
    /** 0xcd: an unsigned 16-bit integer. */
    uint16,
    /** 0xce: an unsigned 32-bit integer. */
    uint32,
    /** 0xcf: an unsigned 64-bit integer. */
    uint64,
    /** 0xd0: a signed 8-bit integer. */
    int8,
    /** 0xd1: a signed 16-bit integer. */
    int16,
    /** 0xd2: a signed 32-bit integer. */
    int32,
    /** 0xd3: a signed 64-bit integer. */
    int64,
    /** 0xc0: nil. */
    nil,
    /** 0xc2: false. */
    bool_false,
    /** 0xc3: true. */
    bool_true,
    /** 0xca: IEEE 754 binary32. */
    float32,
    /** 0xcb: IEEE 754 binary64. */
    float64,
    /** 0xa0 to 0xbf: up to 31 bytes of text, length in the marker. */
    fixstr,
    /** 0xd9: text with an 8-bit length. */
    str8,
    /** 0xda: text with a 16-bit length. */
    str16,
    /** 0xdb: text with a 32-bit length. */
    str32,
    /** 0xc4: bytes with an 8-bit length. */
    bin8,
    /** 0xc5: bytes with a 16-bit length. */
    bin16,
    /** 0xc6: bytes with a 32-bit length. */
    bin32,
    /** 0x90 to 0x9f: up to 15 elements, count in the marker. */
    fixarray,
    /** 0xdc: an array with a 16-bit count. */
    array16,
    /** 0xdd: an array with a 32-bit count. */
    array32,
    /** 0x80 to 0x8f: up to 15 pairs, count in the marker. */
    fixmap,
    /** 0xde: a map with a 16-bit pair count. */
    map16,
    /** 0xdf: a map with a 32-bit pair count. */
    map32,
    /** 0xd4: an extension with 1 byte of data. */
    fixext1,
    /** 0xd5: an extension with 2 bytes of data. */
    fixext2,
    /** 0xd6: an extension with 4 bytes of data. */
    fixext4,
    /** 0xd7: an extension with 8 bytes of data. */
    fixext8,
    /** 0xd8: an extension with 16 bytes of data. */
    fixext16,
    /** 0xc7: an extension with an 8-bit length. */
    ext8,
    /** 0xc8: an extension with a 16-bit length. */
    ext16,
    /** 0xc9: an extension with a 32-bit length. */
    ext32,
};

/** The marker that is never used by the specification. */
inline constexpr std::uint8_t reserved_marker = 0xc1;

/** The extension type of the predefined timestamp. */
inline constexpr std::int8_t timestamp_type = -1;

namespace detail {

/** Static facts about one wire format. */
struct format_traits {
    /** The type the format encodes. */
    message_pack::kind kind;
    /** Bytes before any payload or child, including the marker and fixed data. */
    std::uint8_t head;
    /** Width in bytes of an explicit length or count field, zero if none. */
    std::uint8_t length_bytes;
    /** The first marker of the format. */
    std::uint8_t marker;
    /** Largest length, count or fixed payload the format can declare. */
    std::uint32_t capacity;
};

// clang-format off
/** Facts indexed by format, in enumeration order. */
inline constexpr std::array<format_traits, 36> format_table{{
    {.kind=kind::integer, .head=1, .length_bytes=0, .marker=0x00, .capacity=0},           // positive_fixint
    {.kind=kind::integer, .head=1, .length_bytes=0, .marker=0xe0, .capacity=0},           // negative_fixint
    {.kind=kind::integer, .head=2, .length_bytes=0, .marker=0xcc, .capacity=0},           // uint8
    {.kind=kind::integer, .head=3, .length_bytes=0, .marker=0xcd, .capacity=0},           // uint16
    {.kind=kind::integer, .head=5, .length_bytes=0, .marker=0xce, .capacity=0},           // uint32
    {.kind=kind::integer, .head=9, .length_bytes=0, .marker=0xcf, .capacity=0},           // uint64
    {.kind=kind::integer, .head=2, .length_bytes=0, .marker=0xd0, .capacity=0},           // int8
    {.kind=kind::integer, .head=3, .length_bytes=0, .marker=0xd1, .capacity=0},           // int16
    {.kind=kind::integer, .head=5, .length_bytes=0, .marker=0xd2, .capacity=0},           // int32
    {.kind=kind::integer, .head=9, .length_bytes=0, .marker=0xd3, .capacity=0},           // int64
    {.kind=kind::nil, .head=1, .length_bytes=0, .marker=0xc0, .capacity=0},               // nil
    {.kind=kind::boolean, .head=1, .length_bytes=0, .marker=0xc2, .capacity=0},           // bool_false
    {.kind=kind::boolean, .head=1, .length_bytes=0, .marker=0xc3, .capacity=0},           // bool_true
    {.kind=kind::floating, .head=5, .length_bytes=0, .marker=0xca, .capacity=0},          // float32
    {.kind=kind::floating, .head=9, .length_bytes=0, .marker=0xcb, .capacity=0},          // float64
    {.kind=kind::str, .head=1, .length_bytes=0, .marker=0xa0, .capacity=31},              // fixstr
    {.kind=kind::str, .head=2, .length_bytes=1, .marker=0xd9, .capacity=0xff},            // str8
    {.kind=kind::str, .head=3, .length_bytes=2, .marker=0xda, .capacity=0xffff},          // str16
    {.kind=kind::str, .head=5, .length_bytes=4, .marker=0xdb, .capacity=0xffffffff},      // str32
    {.kind=kind::bin, .head=2, .length_bytes=1, .marker=0xc4, .capacity=0xff},            // bin8
    {.kind=kind::bin, .head=3, .length_bytes=2, .marker=0xc5, .capacity=0xffff},          // bin16
    {.kind=kind::bin, .head=5, .length_bytes=4, .marker=0xc6, .capacity=0xffffffff},      // bin32
    {.kind=kind::array, .head=1, .length_bytes=0, .marker=0x90, .capacity=15},            // fixarray
    {.kind=kind::array, .head=3, .length_bytes=2, .marker=0xdc, .capacity=0xffff},        // array16
    {.kind=kind::array, .head=5, .length_bytes=4, .marker=0xdd, .capacity=0xffffffff},    // array32
    {.kind=kind::map, .head=1, .length_bytes=0, .marker=0x80, .capacity=15},              // fixmap
    {.kind=kind::map, .head=3, .length_bytes=2, .marker=0xde, .capacity=0xffff},          // map16
    {.kind=kind::map, .head=5, .length_bytes=4, .marker=0xdf, .capacity=0xffffffff},      // map32
    {.kind=kind::ext, .head=2, .length_bytes=0, .marker=0xd4, .capacity=1},               // fixext1
    {.kind=kind::ext, .head=2, .length_bytes=0, .marker=0xd5, .capacity=2},               // fixext2
    {.kind=kind::ext, .head=2, .length_bytes=0, .marker=0xd6, .capacity=4},               // fixext4
    {.kind=kind::ext, .head=2, .length_bytes=0, .marker=0xd7, .capacity=8},               // fixext8
    {.kind=kind::ext, .head=2, .length_bytes=0, .marker=0xd8, .capacity=16},              // fixext16
    {.kind=kind::ext, .head=3, .length_bytes=1, .marker=0xc7, .capacity=0xff},            // ext8
    {.kind=kind::ext, .head=4, .length_bytes=2, .marker=0xc8, .capacity=0xffff},          // ext16
    {.kind=kind::ext, .head=6, .length_bytes=4, .marker=0xc9, .capacity=0xffffffff},      // ext32
},};
// clang-format on

/** Facts about a format.
    @param f Wire format.
    @return Its row of the table.
*/
[[nodiscard]] constexpr format_traits const& traits(format f) noexcept {
    return format_table[static_cast<std::size_t>(f)];
}

/** Marker to format, with 0xff for the never-used marker. */
inline constexpr std::array<std::uint8_t, 256> marker_table = [] {
    std::array<std::uint8_t, 256> t{};
    auto const set = [&](unsigned first, unsigned last, format f) {
        for (unsigned m = first; m <= last; ++m) {
            t[m] = static_cast<std::uint8_t>(f);
        }
    };
    set(0x00, 0x7f, format::positive_fixint);
    set(0x80, 0x8f, format::fixmap);
    set(0x90, 0x9f, format::fixarray);
    set(0xa0, 0xbf, format::fixstr);
    set(0xe0, 0xff, format::negative_fixint);
    constexpr std::array<format, 31> named{
        format::nil,     format::fixstr,  format::bool_false, format::bool_true, format::bin8,
        format::bin16,   format::bin32,   format::ext8,       format::ext16,     format::ext32,
        format::float32, format::float64, format::uint8,      format::uint16,    format::uint32,
        format::uint64,  format::int8,    format::int16,      format::int32,     format::int64,
        format::fixext1, format::fixext2, format::fixext4,    format::fixext8,   format::fixext16,
        format::str8,    format::str16,   format::str32,      format::array16,   format::array32,
        format::map16,
    };
    for (unsigned i = 0; i < named.size(); ++i) {
        t[0xc0 + i] = static_cast<std::uint8_t>(named[i]);
    }
    t[0xdf] = static_cast<std::uint8_t>(format::map32);
    t[reserved_marker] = 0xff;
    return t;
}();

/** Read an unsigned big-endian field.
    @param p First byte.
    @param n Width in bytes, at most 8.
    @return The value.
*/
[[nodiscard]] constexpr std::uint64_t load_be(std::byte const* p, std::size_t n) noexcept {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < n; ++i) {
        v = (v << 8u) | std::to_integer<std::uint64_t>(p[i]);
    }
    return v;
}

/** Write an unsigned big-endian field.
    @param p First byte of the destination.
    @param v Value.
    @param n Width in bytes, at most 8.
*/
constexpr void store_be(std::byte* p, std::uint64_t v, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) {
        p[i] = static_cast<std::byte>(v >> (8 * (n - 1 - i)));
    }
}

/** An integer as sign and 64 bits. */
struct integer_parts {
    /** The value is negative and bits hold its two's complement. */
    bool negative{};
    /** Unsigned value, or two's complement when negative. */
    std::uint64_t bits{};
};

/** Decode the complete head of an integer token.
    @param f An integer format.
    @param head Marker and fixed data, exactly head_size(f) bytes.
    @return Sign and bits.
*/
[[nodiscard]] constexpr integer_parts decode_integer(format f, byte_view head) noexcept {
    auto const marker = std::to_integer<std::uint8_t>(head[0]);
    switch (f) {
        case format::positive_fixint: return {.negative = false, .bits = marker};
        case format::negative_fixint:
            return {
                .negative = true,
                .bits = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(static_cast<std::int8_t>(marker))),
            };
        case format::uint8:
        case format::uint16:
        case format::uint32:
        case format::uint64:
            return {.negative = false, .bits = load_be(head.data() + 1, head.size() - 1)};
        default: break;
    }
    // int8 to int64: sign-extend the field to 64 bits. Flipping the field's sign bit and
    // subtracting it again extends the sign in unsigned arithmetic.
    auto const width = 8 * (head.size() - 1);
    auto const raw = load_be(head.data() + 1, head.size() - 1);
    auto const sign = std::uint64_t{1} << (width - 1);
    auto const value = static_cast<std::int64_t>((raw ^ sign) - sign);
    return {.negative = value < 0, .bits = static_cast<std::uint64_t>(value)};
}

}  // namespace detail

/** An extension value: a signed type and opaque data. */
struct extension {
    /** Type from -128 to 127; negative types are reserved by the specification. */
    std::int8_t type{};
    /** Data bytes, borrowed. */
    byte_view data{};
};

/** The raw bits of an IEEE value and their width. */
struct float_bits {
    /** 32 for binary32, 64 for binary64. */
    std::uint8_t width{};
    /** The bit pattern in the low `width` bits. */
    std::uint64_t bits{};
};

/** The wire format a marker byte announces.
    @param marker First byte of a token.
    @return The format, or nullopt for the never-used marker 0xc1.
*/
[[nodiscard]] constexpr std::optional<format> format_of(std::uint8_t marker) noexcept {
    auto const f = detail::marker_table[marker];
    if (f == 0xff) {
        return std::nullopt;
    }
    return static_cast<format>(f);
}

/** The type a wire format encodes.
    @param f Wire format.
    @return Its kind.
*/
[[nodiscard]] constexpr kind kind_of(format f) noexcept {
    return detail::traits(f).kind;
}

/** Bytes before the payload or the first child, including the marker.

    For integers, floats, nil and booleans this is the whole token. For an
    extension it includes the type byte.
    @param f Wire format.
    @return The head size in bytes.
*/
[[nodiscard]] constexpr std::size_t head_size(format f) noexcept {
    return detail::traits(f).head;
}

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_TYPES_HPP
