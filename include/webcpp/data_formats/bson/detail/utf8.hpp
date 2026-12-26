// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_DETAIL_UTF8_HPP
#define WEBCPP_DATA_FORMATS_BSON_DETAIL_UTF8_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/types.hpp>
#include <webcpp/data_formats/detail/utf8.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::bson::detail {

/** An incremental validator of well-formed UTF-8 (RFC 3629).

    It rejects overlong forms, surrogates, code points above U+10FFFF, stray
    continuation bytes and truncated sequences, across any fragmentation.
    U+0000 is valid. Offsets are absolute and name the first byte of the
    offending sequence.
*/
class utf8_validator {
    std::uint8_t need_{};
    std::uint8_t lo_{0x80};
    std::uint8_t hi_{0xbf};
    std::size_t start_{};

public:
    /** Forget any pending sequence. */
    void reset() noexcept {
        need_ = 0;
        lo_ = 0x80;
        hi_ = 0xbf;
    }

    /** Whether no sequence is pending. */
    [[nodiscard]] bool complete() const noexcept { return need_ == 0; }

    /** Absolute offset of the pending sequence's first byte. */
    [[nodiscard]] std::size_t pending_offset() const noexcept { return start_; }

    /** Check a fragment.
        @param data Fragment bytes.
        @param base Absolute offset of data[0].
        @return The absolute offset of the first bad sequence, if any.
    */
    std::optional<std::size_t> feed(byte_view data, std::size_t base) noexcept {
        if (need_ == 0 && data_formats::detail::short_ascii(data.data(), data.size())) {
            return std::nullopt;
        }
        auto const* p = reinterpret_cast<std::uint8_t const*>(data.data());
        std::size_t const n = data.size();
        std::size_t i = 0;
        while (i < n) {
            if (need_ == 0) {
                i = skip_ascii(p, i, n);
                if (i == n) {
                    break;
                }
                auto const b = p[i];
                if (b < 0x80) {
                    ++i;
                    continue;
                }
                start_ = base + i;
                if (!lead(b)) {
                    return start_;
                }
                ++i;
                continue;
            }
            auto const b = p[i];
            if (b < lo_ || b > hi_) {
                return start_;
            }
            lo_ = 0x80;
            hi_ = 0xbf;
            --need_;
            ++i;
        }
        return std::nullopt;
    }

private:
    /** The first index from i that does not start eight ASCII bytes, or n. */
    static std::size_t skip_ascii(std::uint8_t const* p, std::size_t i, std::size_t n) noexcept {
        while (i + 8 <= n) {
            std::uint64_t word = 0;
            std::memcpy(&word, p + i, 8);
            if ((word & 0x8080808080808080ULL) != 0u) {
                break;
            }
            i += 8;
        }
        return i;
    }

    /** Start the sequence a lead byte b opens; false when b opens none. */
    bool lead(std::uint8_t b) noexcept {
        if (b >= 0xc2 && b <= 0xdf) {
            need_ = 1;
        } else if (b == 0xe0) {
            need_ = 2;
            lo_ = 0xa0;
        } else if ((b >= 0xe1 && b <= 0xec) || b == 0xee || b == 0xef) {
            need_ = 2;
        } else if (b == 0xed) {
            need_ = 2;
            hi_ = 0x9f;
        } else if (b == 0xf0) {
            need_ = 3;
            lo_ = 0x90;
        } else if (b >= 0xf1 && b <= 0xf3) {
            need_ = 3;
        } else if (b == 0xf4) {
            need_ = 3;
            hi_ = 0x8f;
        } else {
            return false;
        }
        return true;
    }
};

/** Validate complete text.
    @param text Candidate UTF-8.
    @return The index of the first bad sequence, if any.
*/
[[nodiscard]] inline std::optional<std::size_t> find_invalid_utf8(std::string_view text) noexcept {
    utf8_validator v;
    if (auto bad = v.feed(as_bytes(text), 0)) {
        return bad;
    }
    if (!v.complete()) {
        return v.pending_offset();
    }
    return std::nullopt;
}

}  // namespace webcpp::data_formats::bson::detail

#endif  // WEBCPP_DATA_FORMATS_BSON_DETAIL_UTF8_HPP
