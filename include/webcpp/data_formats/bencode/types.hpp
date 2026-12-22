// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_TYPES_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_TYPES_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <memory_resource>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::bencode {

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

/** The four wire kinds. */
enum class kind {
    /** An integer with exact decimal digits. */
    integer,
    /** An arbitrary sequence of octets. */
    byte_string,
    /** An ordered sequence of values. */
    array,
    /** Unique byte keys in ascending order, each paired with one value. */
    object,
};

/** Integral destination for a Bencode number.

    @tparam T The exact integer type requested by the caller.

    Signed and unsigned byte-sized integers are allowed. Booleans and
    character code units require an explicit application mapping.
*/
template <class T>
concept integer_target =
    std::integral<T> && std::same_as<T, std::remove_cv_t<T>> && !std::same_as<T, bool> &&
    !std::same_as<T, char> && !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> &&
    !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

/** Read-only span of borrowed octets. */
using byte_view = std::span<std::byte const>;
/** Writable span over caller-supplied storage. */
using buffer = std::span<std::byte>;

/** Position from the beginning of a source, in octets. */
struct byte_offset {
    /** Number of octets before this position. */
    std::size_t value{};
    /** Compare two byte positions.
     @return Their ordering by offset.
    */
    friend constexpr auto operator<=>(byte_offset, byte_offset) = default;
};

/** Index in a descriptor table. */
struct token_index {
    /** Zero-based position in the table. */
    std::size_t value{};
    /** Compare two table positions.
     @return Their ordering by index.
    */
    friend constexpr auto operator<=>(token_index, token_index) = default;
};

/** Half-open source interval, with begin and end in the same input. */
struct source_range {
    /** First byte in the range. */
    byte_offset begin{};
    /** Position just past the range: the range stops before this byte. */
    byte_offset end{};
    /** Compare both boundaries.
     @return True if the two ranges have identical offsets.
    */
    friend constexpr bool operator==(source_range, source_range) = default;
};

/** Borrow exactly the bytes in text, including embedded NULs.
 @param text Characters kept alive by the caller.
 @return A byte span over the same storage.
*/
inline byte_view as_bytes(std::string_view text) noexcept {
    return std::as_bytes(std::span{text.data(), text.size()});
}

/** Borrow the array excluding only a final NUL terminator.
 @tparam N Total character count including any terminator.
 @param data Array whose embedded zero bytes are preserved.
 @return A byte span over the original array.
*/
template <std::size_t N>
// NOLINTNEXTLINE(modernize-avoid-c-arrays): a string literal keeps its length in its type
inline byte_view as_bytes(char const (&data)[N]) noexcept {
    return as_bytes(std::string_view(data, N - (data[N - 1] == 0)));
}

/** Borrow a character view without decoding or validating Unicode.
 @param input Payload bytes.
 @return An explicitly sized character view of the same bytes.
*/
inline std::string_view as_text(byte_view input) noexcept {
    if (input.empty()) {
        return {};
    }
    return {reinterpret_cast<char const*>(input.data()), input.size()};
}

/** Single-pass source of octets.
 @tparam R Input range yielding byte values.
*/
template <class R>
concept byte_input_range =
    std::ranges::input_range<R> && std::same_as<std::ranges::range_value_t<R>, std::byte> &&
    std::convertible_to<std::ranges::range_reference_t<R>, std::byte>;

/** A contiguous, sized and borrowed source usable by indexed reads.
 @tparam R Source range of bytes.
 @note The caller keeps the storage stable for the entire borrowing period.
*/
template <class R>
concept stable_byte_range =
    byte_input_range<R> && std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
    std::ranges::borrowed_range<R> && std::constructible_from<byte_view, R>;

/** Lexicographic order of unsigned octets with the shorter equal prefix first. */
struct byte_less {
    /** Enables lookup with a compatible borrowed key. */
    using is_transparent = void;

    /** Compares two keys in wire order without interpreting character data.
     @param lhs First key.
     @param rhs Second key.
     @return True when the first payload precedes the second.
    */
    constexpr bool operator()(byte_view lhs, byte_view rhs) const noexcept {
        if (std::is_constant_evaluated()) {
            return std::ranges::lexicographical_compare(lhs, rhs);
        }
        auto const n = (std::min)(lhs.size(), rhs.size());
        auto const order = n != 0 ? std::memcmp(lhs.data(), rhs.data(), n) : 0;
        return order < 0 || (order == 0 && lhs.size() < rhs.size());
    }
};

}  // namespace webcpp::data_formats::bencode

#endif  // WEBCPP_DATA_FORMATS_BENCODE_TYPES_HPP
