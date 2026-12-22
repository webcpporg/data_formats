// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_TYPES_HPP
#define WEBCPP_DATA_FORMATS_BSON_TYPES_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/wire/bytes.hpp>

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>

namespace webcpp::data_formats::bson {

/** Borrowed read-only octets. */
using wire::byte_view;

/** View the characters of a string as octets without copying.
    @param text Characters, embedded zeroes included.
    @return The same storage as bytes.
*/
[[nodiscard]] inline byte_view as_bytes(std::string_view text) noexcept {
    return wire::as_bytes(text);
}

/** View octets as characters without copying or validating them.
    @param bytes Octets.
    @return The same storage as characters.
*/
[[nodiscard]] inline std::string_view as_text(byte_view bytes) noexcept {
    return wire::as_text(bytes);
}

/** The largest document, string or binary the format can express: the int32 maximum. */
inline constexpr std::size_t format_max_size = 0x7fffffff;

/** The MongoDB server's maximum stored document size (16 MiB).

    This is a server policy, not a BSON format rule. Select it with
    limits::max_document_size when the output is meant for a MongoDB server.
*/
inline constexpr std::size_t mongodb_max_document_size = std::size_t{16} * 1024 * 1024;

/** The element types of BSON 1.1, valued as their type bytes.

    `undefined`, `db_pointer` and `symbol` are deprecated by the specification;
    they are read, preserved and written like every other type.
    `javascript_with_scope` is deprecated by MongoDB and is fully supported.
*/
enum class element_type : std::uint8_t {
    /** 0x01: IEEE 754 binary64. */
    float64 = 0x01,
    /** 0x02: UTF-8 string. */
    string = 0x02,
    /** 0x03: embedded document. */
    document = 0x03,
    /** 0x04: array, a document keyed "0", "1", ... */
    array = 0x04,
    /** 0x05: binary data with a subtype. */
    binary = 0x05,
    /** 0x06: undefined (deprecated). */
    undefined = 0x06,
    /** 0x07: 12-byte ObjectId. */
    object_id = 0x07,
    /** 0x08: boolean, one byte 0x00 or 0x01. */
    boolean = 0x08,
    /** 0x09: UTC datetime, int64 milliseconds since the Unix epoch. */
    datetime = 0x09,
    /** 0x0A: null. */
    null = 0x0a,
    /** 0x0B: regular expression, pattern and options cstrings. */
    regex = 0x0b,
    /** 0x0C: DBPointer, namespace string and ObjectId (deprecated). */
    db_pointer = 0x0c,
    /** 0x0D: JavaScript code. */
    javascript = 0x0d,
    /** 0x0E: symbol (deprecated). */
    symbol = 0x0e,
    /** 0x0F: JavaScript code with a scope document. */
    javascript_with_scope = 0x0f,
    /** 0x10: int32. */
    int32 = 0x10,
    /** 0x11: timestamp, increment then seconds, both uint32. */
    timestamp = 0x11,
    /** 0x12: int64. */
    int64 = 0x12,
    /** 0x13: IEEE 754 decimal128, BID encoding. */
    decimal128 = 0x13,
    /** 0xFF: min key. */
    min_key = 0xff,
    /** 0x7F: max key. */
    max_key = 0x7f,
};

/** Whether a byte names an element type of BSON 1.1.
    @param b Candidate type byte.
    @return True for 0x01-0x13, 0x7F and 0xFF.
*/
[[nodiscard]] constexpr bool is_element_type(std::uint8_t b) noexcept {
    return (b >= 0x01 && b <= 0x13) || b == 0x7f || b == 0xff;
}

/** The fixed payload size of a type, or -1 when the payload is length-delimited.
    @param t Element type.
    @return 0 for valueless types, the byte count for fixed-width types, -1 otherwise.
*/
[[nodiscard]] constexpr int fixed_size(element_type t) noexcept {
    switch (t) {
        case element_type::float64:
        case element_type::datetime:
        case element_type::timestamp:
        case element_type::int64: return 8;
        case element_type::int32: return 4;
        case element_type::boolean: return 1;
        case element_type::object_id: return 12;
        case element_type::decimal128: return 16;
        case element_type::undefined:
        case element_type::null:
        case element_type::min_key:
        case element_type::max_key: return 0;
        default: return -1;
    }
}

/** Binary subtypes the specification names. Every byte value is a valid subtype. */
namespace binary_subtype {
/** Generic binary data, the default. */
inline constexpr std::uint8_t generic = 0x00;
/** Function. */
inline constexpr std::uint8_t function = 0x01;
/** Binary (old): the data holds an inner int32 length; read and written transparently. */
inline constexpr std::uint8_t binary_old = 0x02;
/** UUID (old), legacy byte order. */
inline constexpr std::uint8_t uuid_old = 0x03;
/** UUID. */
inline constexpr std::uint8_t uuid = 0x04;
/** MD5. */
inline constexpr std::uint8_t md5 = 0x05;
/** Encrypted BSON value. */
inline constexpr std::uint8_t encrypted = 0x06;
/** Compressed BSON column. */
inline constexpr std::uint8_t compressed_column = 0x07;
/** Sensitive data. */
inline constexpr std::uint8_t sensitive = 0x08;
/** Vector. */
inline constexpr std::uint8_t vector = 0x09;
/** First user-defined subtype; 0x80-0xFF are user-defined. */
inline constexpr std::uint8_t user_defined = 0x80;
}  // namespace binary_subtype

/** A 12-byte ObjectId, kept exactly as encoded.

    Generation is not provided.
*/
struct object_id {
    /** The bytes in wire order. */
    std::array<std::byte, 12> bytes{};

    /** Compare the bytes.
        @return True when all twelve bytes are equal.
    */
    friend constexpr bool operator==(object_id const&, object_id const&) = default;
};

/** An IEEE 754-2008 decimal128 value in BID encoding, kept exactly as encoded.

    No normalization or text conversion is applied: NaN payloads, signaling
    NaNs and non-canonical encodings are preserved bit for bit.
*/
struct decimal128 {
    /** The 16 bytes in wire order (little-endian). */
    std::array<std::byte, 16> bytes{};

    /** The low 64 bits of the 128-bit value.
        @return Bits 0-63.
    */
    [[nodiscard]] constexpr std::uint64_t low() const noexcept { return load(0); }

    /** The high 64 bits of the 128-bit value, sign bit included.
        @return Bits 64-127.
    */
    [[nodiscard]] constexpr std::uint64_t high() const noexcept { return load(8); }

    /** Compare the bytes, not the decimal values.
        @return True when all sixteen bytes are equal.
    */
    friend constexpr bool operator==(decimal128 const&, decimal128 const&) = default;

private:
    [[nodiscard]] constexpr std::uint64_t load(std::size_t at) const noexcept {
        std::uint64_t v = 0;
        for (std::size_t i = 8; i-- > 0;) {
            v = (v << 8U) | static_cast<std::uint64_t>(bytes[at + i]);
        }
        return v;
    }
};

/** A BSON timestamp: the low 32 bits are an increment, the high 32 bits seconds. */
struct timestamp {
    /** The ordinal within the second, written first. */
    std::uint32_t increment{};
    /** Seconds since the Unix epoch, written second. */
    std::uint32_t seconds{};

    /** Compare both fields.
        @return True when the increments and the seconds are equal.
    */
    friend constexpr bool operator==(timestamp const&, timestamp const&) = default;
};

/** A UTC datetime: signed milliseconds since the Unix epoch, as encoded. */
struct utc_datetime {
    /** Milliseconds since 1970-01-01T00:00:00Z, negative before it. */
    std::int64_t milliseconds{};

    /** Compare the instants.
        @return True when the milliseconds are equal.
    */
    friend constexpr bool operator==(utc_datetime const&, utc_datetime const&) = default;
};

/** A regular expression borrowed from its encoding. */
struct regex_view {
    /** The pattern, without its terminator. */
    std::string_view pattern;
    /** The option characters, exactly as encoded. */
    std::string_view options;
};

/** A DBPointer borrowed from its encoding. */
struct db_pointer_view {
    /** The namespace string ("database.collection"). */
    std::string_view collection;
    /** The ObjectId. */
    bson::object_id id;
};

/** A binary value borrowed from its encoding. */
struct binary_view {
    /** The subtype byte. */
    std::uint8_t subtype{};
    /** The data: for subtype 0x02 the inner payload, without its inner length. */
    byte_view data;
};

/** A contiguous, sized range of bytes whose storage outlives the range object.

    Views and cursors borrow their input; a temporary owning container would
    leave them dangling, so it does not satisfy this concept.
    @tparam R Candidate range.
*/
template <class R>
concept stable_byte_range = std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
                            std::ranges::borrowed_range<R> &&
                            (std::same_as<std::ranges::range_value_t<R>, std::byte> ||
                             std::same_as<std::ranges::range_value_t<R>, unsigned char>);

/** Borrow the bytes of a stable range.
    @tparam R Stable contiguous byte range.
    @param r Range kept alive by the caller.
    @return The same storage as bytes.
*/
template <stable_byte_range R>
[[nodiscard]] byte_view borrow(R&& r) noexcept {
    auto const* p = std::ranges::data(r);
    return {reinterpret_cast<std::byte const*>(p), static_cast<std::size_t>(std::ranges::size(r))};
}

namespace detail {

/** Read a little-endian unsigned integer of N bytes. */
template <class T>
[[nodiscard]] inline T load_le(std::byte const* p) noexcept {
    static_assert(std::is_unsigned_v<T>);
    T v{};
    for (std::size_t i = sizeof(T); i-- > 0;) {
        v = static_cast<T>((v << 8U) | static_cast<T>(p[i]));
    }
    return v;
}

/** Read a little-endian int32. */
[[nodiscard]] inline std::int32_t load_i32(std::byte const* p) noexcept {
    return static_cast<std::int32_t>(load_le<std::uint32_t>(p));
}

/** Write a little-endian unsigned integer of N bytes. */
template <class T>
inline void store_le(std::byte* p, T v) noexcept {
    static_assert(std::is_unsigned_v<T>);
    if constexpr (sizeof(T) == 1) {
        // One byte needs no shift: MSVC reports v >> 8 on a 1-byte type as a
        // shift by too large an amount (C4333) whatever the promotion.
        p[0] = static_cast<std::byte>(v);
    } else {
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            p[i] = static_cast<std::byte>(v & 0xffU);
            v = static_cast<T>(v >> 8U);
        }
    }
}

}  // namespace detail

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_TYPES_HPP
