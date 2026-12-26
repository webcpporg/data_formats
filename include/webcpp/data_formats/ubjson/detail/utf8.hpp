// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_DETAIL_UTF8_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_DETAIL_UTF8_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/detail/utf8.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace webcpp::data_formats::ubjson::detail {

/** Index returned when a fragment has no offending byte. */
inline constexpr std::size_t no_error = static_cast<std::size_t>(-1);

/** An incremental UTF-8 well-formedness check, resumable at any byte.

    It rejects overlong forms, surrogates, code points above U+10FFFF, stray
    continuation bytes and truncated sequences (Unicode table 3-7).
*/
class utf8_state {
    std::uint8_t need_{};
    std::uint8_t seen_{};
    std::uint8_t lo_{0x80};
    std::uint8_t hi_{0xbf};

    // The index after the whole 8-byte words of ASCII that start at i.
    static std::size_t ascii_words_end(unsigned char const* p, std::size_t i,
                                       std::size_t n) noexcept {
        while (n - i >= 8) {
            std::uint64_t word = 0;
            std::memcpy(&word, p + i, 8);
            if ((word & 0x8080808080808080ULL) != 0u) {
                break;
            }
            i += 8;
        }
        return i;
    }

    // Open a sequence at a byte of 0x80 or more; false when it leads none.
    bool lead(unsigned c) noexcept {
        if (c < 0xc2 || c >= 0xf5) {
            return false;
        }
        if (c < 0xe0) {
            need_ = 1;
            lo_ = 0x80;
            hi_ = 0xbf;
        } else if (c < 0xf0) {
            need_ = 2;
            lo_ = c == 0xe0 ? 0xa0 : 0x80;
            hi_ = c == 0xed ? 0x9f : 0xbf;
        } else {
            need_ = 3;
            lo_ = c == 0xf0 ? 0x90 : 0x80;
            hi_ = c == 0xf4 ? 0x8f : 0xbf;
        }
        seen_ = 1;
        return true;
    }

    // Take a continuation byte of the open sequence; false when out of range.
    bool follow(unsigned c) noexcept {
        if (c < lo_ || c > hi_) {
            return false;
        }
        lo_ = 0x80;
        hi_ = 0xbf;
        --need_;
        seen_ = (need_ != 0u) ? static_cast<std::uint8_t>(seen_ + 1) : 0;
        return true;
    }

public:
    /** Forget a pending sequence. */
    void reset() noexcept { *this = {}; }

    /** Check one fragment after the previous ones.
        @param part Next bytes of the text.
        @return Index of the first offending byte in part, or no_error.
    */
    std::size_t feed(byte_view part) noexcept {
        if (need_ == 0 && data_formats::detail::short_ascii(part.data(), part.size())) {
            return no_error;
        }
        auto const* p = reinterpret_cast<unsigned char const*>(part.data());
        std::size_t const n = part.size();
        std::size_t i = 0;
        while (i < n) {
            if (need_ == 0) {
                i = ascii_words_end(p, i, n);
                if (i == n) {
                    break;
                }
                if (p[i] < 0x80) {
                    ++i;
                    continue;
                }
                if (!lead(p[i])) {
                    return i;
                }
            } else if (!follow(p[i])) {
                return i;
            }
            ++i;
        }
        return no_error;
    }

    /** Whether the text so far ends on a character boundary. */
    [[nodiscard]] bool complete() const noexcept { return need_ == 0; }

    /** Bytes of the pending truncated sequence, zero on a boundary. */
    [[nodiscard]] std::size_t pending() const noexcept { return seen_; }
};

/** Check a complete text.
    @param text Bytes to check.
    @return Index of the first offending byte (the lead byte of a truncated
    final sequence), or no_error.
*/
[[nodiscard]] inline std::size_t check_utf8(byte_view text) noexcept {
    utf8_state state;
    auto const bad = state.feed(text);
    if (bad != no_error) {
        return bad;
    }
    return state.complete() ? no_error : text.size() - state.pending();
}

}  // namespace webcpp::data_formats::ubjson::detail

#endif  // WEBCPP_DATA_FORMATS_UBJSON_DETAIL_UTF8_HPP
