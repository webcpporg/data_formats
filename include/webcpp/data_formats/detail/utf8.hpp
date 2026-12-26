// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_DETAIL_UTF8_HPP
#define WEBCPP_DATA_FORMATS_DETAIL_UTF8_HPP

#include <webcpp/data_formats/config.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace webcpp::data_formats::detail {

/** Test short ASCII spans without reading outside the fragment. */
template <class Unit>
[[nodiscard]] inline bool short_ascii(Unit const* p, std::size_t size) noexcept {
    static_assert(sizeof(Unit) == 1);
    if (size < 4 || size > 16) {
        return false;
    }
    if (size < 8) {
        std::uint32_t left{};
        std::uint32_t right{};
        std::memcpy(&left, p, 4);
        std::memcpy(&right, p + size - 4, 4);
        return ((left | right) & 0x80808080U) == 0;
    }
    std::uint64_t left{};
    std::uint64_t right{};
    std::memcpy(&left, p, 8);
    std::memcpy(&right, p + size - 8, 8);
    return ((left | right) & 0x8080808080808080ULL) == 0;
}

/** What the lead byte of a multi-byte sequence says of it. */
struct utf8_lead {
    /** Bytes in the sequence; zero when the byte starts none. */
    std::uint8_t length{};
    /** Least second byte. */
    std::uint8_t low = 0x80;
    /** Greatest second byte. */
    std::uint8_t high = 0xbf;
};

/** Classify the lead byte of a multi-byte sequence.

    The range of the second byte excludes overlong forms (after E0 and F0),
    surrogates (after ED) and code points above U+10FFFF (after F4).
    @param c A byte from 0x80 up.
    @return The sequence it starts, of length zero for a byte that starts none.
*/
[[nodiscard]] constexpr utf8_lead lead_of(std::uint8_t c) noexcept {
    if (c >= 0xc2 && c <= 0xdf) {
        return {.length = 2};
    }
    if (c == 0xe0) {
        return {.length = 3, .low = 0xa0};
    }
    if (c == 0xed) {
        return {.length = 3, .high = 0x9f};
    }
    if (c >= 0xe1 && c <= 0xef) {
        return {.length = 3};
    }
    if (c == 0xf0) {
        return {.length = 4, .low = 0x90};
    }
    if (c == 0xf4) {
        return {.length = 4, .high = 0x8f};
    }
    if (c >= 0xf1 && c <= 0xf3) {
        return {.length = 4};
    }
    return {};
}

/** Check well-formed UTF-8 in code units of one byte each.

    Overlong forms, surrogates (U+D800 to U+DFFF), code points above
    U+10FFFF, stray continuation bytes and truncated sequences are rejected.
    Embedded zeroes are valid.
    @tparam Unit std::byte or char.
    @param text First code unit.
    @param n Number of code units.
    @return True when every sequence is well formed.
*/
template <class Unit>
[[nodiscard]] constexpr bool valid_utf8_units(Unit const* text, std::size_t n) noexcept {
    if !consteval {
        if (short_ascii(text, n)) {
            return true;
        }
    }
    auto const at = [text](std::size_t i) { return static_cast<std::uint8_t>(text[i]); };
    std::size_t i = 0;
    while (i < n) {
        auto const c = at(i);
        if (c < 0x80) {
            ++i;
            continue;
        }
        auto const lead = lead_of(c);
        if (lead.length == 0 || n - i < lead.length) {
            return false;
        }
        auto const second = at(i + 1);
        if (second < lead.low || second > lead.high) {
            return false;
        }
        for (std::size_t k = 2; k < lead.length; ++k) {
            if ((at(i + k) & 0xc0u) != 0x80) {
                return false;
            }
        }
        i += lead.length;
    }
    return true;
}

/** Check a text view as UTF-8, including in constant expressions.
    @param text Characters to check.
    @return True when every sequence is well formed.
*/
[[nodiscard]] constexpr bool valid_utf8_text(std::string_view text) noexcept {
    return valid_utf8_units(text.data(), text.size());
}

}  // namespace webcpp::data_formats::detail

#endif  // WEBCPP_DATA_FORMATS_DETAIL_UTF8_HPP
