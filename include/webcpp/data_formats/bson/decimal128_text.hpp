// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_DECIMAL128_TEXT_HPP
#define WEBCPP_DATA_FORMATS_BSON_DECIMAL128_TEXT_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::bson {
namespace detail {

/** Four little-endian limbs for a Decimal128 coefficient. */
using decimal_words = std::array<std::uint32_t, 4>;

// The coefficient fits in 113 bits. Four little-endian limbs work on
// wasm32 and on compilers without a native 128-bit integer type.
/** Combine the coefficient with the sign and exponent in BSON byte order. */
[[nodiscard]] inline decimal128 decimal_pack(decimal_words words, std::uint32_t flags) noexcept {
    words[3] |= flags;
    decimal128 result;
    for (std::size_t i = 0; i < result.bytes.size(); ++i) {
        result.bytes[i] = static_cast<std::byte>((words[i / 4] >> (8U * (i % 4))) & 0xffU);
    }
    return result;
}

/** Match a special decimal value against its lowercase ASCII spelling. */
[[nodiscard]] inline bool decimal_word(std::string_view input, std::string_view lower) noexcept {
    return std::ranges::equal(input, lower, [](char a, char b) {
        return a == b || (a >= 'A' && a <= 'Z' && a - 'A' == b - 'a');
    });
}

/** Consume an optional leading sign and report whether it was negative. */
inline bool decimal_sign(std::string_view& input) noexcept {
    bool const negative = input.starts_with('-');
    if (negative || input.starts_with('+')) {
        input.remove_prefix(1);
    }
    return negative;
}

// Keep at most 34 significant digits. A discarded digit must be zero.
// Bound the counters so that adding a signed explicit exponent is always safe.
/** Accumulate an exact coefficient and decimal exponent with bounded counters. */
struct decimal_digits {
    // Keep a windows.h max macro from expanding.
    /** Maximum input length that leaves room for signed exponent arithmetic. */
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    static constexpr auto max_input = (std::numeric_limits<std::int64_t>::max)() / 8;
    /** Significant decimal digits in decreasing order of place value. */
    std::array<unsigned, 34> digits{};
    /** Number of stored digits, zero for a zero coefficient. */
    std::size_t count{};
    /** Power of ten applied to the stored coefficient. */
    std::int64_t exponent{};

    /** Read the mantissa and reject any inexact truncation. */
    bool consume(std::string_view& input) noexcept {
        bool point = false;
        bool any = false;
        while (!input.empty()) {
            char const c = input.front();
            if (c == '.' && !point) {
                point = true;
            } else if (c >= '0' && c <= '9') {
                any = true;
                if (point) {
                    --exponent;
                }
                if (count == digits.size()) {
                    if (c != '0') {
                        return false;
                    }
                    ++exponent;
                } else if (count != 0 || c != '0') {
                    digits[count++] = static_cast<unsigned>(c - '0');
                }
            } else {
                break;
            }
            input.remove_prefix(1);
        }
        return any;
    }

    /** Apply a signed exponent while checking every remaining character. */
    bool scale(std::string_view input) noexcept {
        if (input.empty()) {
            return true;
        }
        if (input.front() != 'e' && input.front() != 'E') {
            return false;
        }
        input.remove_prefix(1);
        bool const negative = decimal_sign(input);
        if (input.empty()) {
            return false;
        }
        // An exponent this large cannot be cancelled by the mantissa.
        // Check the remaining characters even after saturation.
        constexpr auto bound = max_input * 2;
        std::int64_t magnitude = 0;
        for (char const c : input) {
            if (c < '0' || c > '9') {
                return false;
            }
            magnitude = magnitude > (bound - 9) / 10 ? bound : (magnitude * 10) + (c - '0');
        }
        exponent += negative ? -magnitude : magnitude;
        return true;
    }

    /** Rescale by exact powers of ten to fit the stored exponent range. */
    bool normalize() noexcept {
        if (count == 0) {
            exponent = std::clamp<std::int64_t>(exponent, -6176, 6111);
            return true;
        }
        while (exponent < -6176 && count > 1 && digits[count - 1] == 0) {
            --count;
            ++exponent;
        }
        while (exponent > 6111 && count < digits.size()) {
            digits[count++] = 0;
            --exponent;
        }
        return exponent >= -6176 && exponent <= 6111;
    }

    /** Convert the stored decimal digits to a binary integer. */
    [[nodiscard]] decimal_words coefficient() const noexcept {
        decimal_words words{};
        for (std::size_t i = 0; i < count; ++i) {
            std::uint64_t carry = digits[i];
            for (auto& word : words) {
                carry += static_cast<std::uint64_t>(word) * 10U;
                word = static_cast<std::uint32_t>(carry);
                carry >>= 32U;
            }
        }
        return words;
    }
};

/** Append the canonical finite spelling for the supplied digits and exponent. */
inline void append_decimal(std::string& out, std::string_view digits, int exponent) {
    int const adjusted = exponent + static_cast<int>(digits.size()) - 1;
    if (exponent > 0 || adjusted < -6) {
        out += digits.front();
        if (digits.size() > 1) {
            out += '.';
            out += digits.substr(1);
        }
        out += adjusted >= 0 ? "E+" : "E";
        out += std::to_string(adjusted);
    } else if (exponent == 0) {
        out += digits;
    } else if (adjusted < 0) {
        out += "0.";
        out.append(static_cast<std::size_t>(-adjusted - 1), '0');
        out += digits;
    } else {
        auto const point = static_cast<std::size_t>(adjusted) + 1;
        out += digits.substr(0, point);
        out += '.';
        out += digits.substr(point);
    }
}

}  // namespace detail

/** Parse an exact decimal128 with no whitespace, rounding or heap allocation.
    @param text A decimal numeral or a case-insensitive NaN, Inf or Infinity.
    @return The BID representation, or invalid_decimal128_text.
*/
[[nodiscard]] inline boost::system::result<decimal128> parse_decimal128(
    std::string_view text) noexcept {
    if (std::cmp_greater(text.size(), detail::decimal_digits::max_input)) {
        return make_error_code(errc::invalid_decimal128_text);
    }
    auto const sign = detail::decimal_sign(text) ? 0x80000000U : 0U;
    if (detail::decimal_word(text, "nan")) {
        return detail::decimal_pack({}, sign | 0x7c000000U);
    }
    if (detail::decimal_word(text, "inf") || detail::decimal_word(text, "infinity")) {
        return detail::decimal_pack({}, sign | 0x78000000U);
    }
    detail::decimal_digits digits;
    if (!digits.consume(text) || !digits.scale(text) || !digits.normalize()) {
        return make_error_code(errc::invalid_decimal128_text);
    }
    auto const biased = static_cast<std::uint32_t>(digits.exponent + 6176);
    return detail::decimal_pack(digits.coefficient(), sign | (biased << 17U));
}

/** Format a decimal128 for Extended JSON, preserving the quantum of finite values.
    @param value The raw BID value.
    @return Canonical decimal text. All NaNs become NaN. Noncanonical coefficients become zero.
*/
[[nodiscard]] inline std::string format_decimal128(decimal128 const& value) {
    auto const high = value.high();
    auto const low = value.low();
    auto const combination = (high >> 58U) & 31U;
    if (combination == 31U) {
        return "NaN";
    }
    std::string out = (high >> 63U) != 0 ? "-" : "";
    if (combination == 30U) {
        return out + "Infinity";
    }
    bool const steering = combination >= 24U;
    int const exponent = static_cast<int>((high >> (steering ? 47U : 49U)) & 0x3fffU) - 6176;
    detail::decimal_words words{};
    if (!steering) {
        words = {
            static_cast<std::uint32_t>(low),
            static_cast<std::uint32_t>(low >> 32U),
            static_cast<std::uint32_t>(high),
            static_cast<std::uint32_t>((high >> 32U) & 0x1ffffU),
        };
    }
    // A 113-bit coefficient has at most 35 digits. Only 34 are canonical.
    std::array<char, 35> buffer{};
    auto start = buffer.size();
    do {
        std::uint64_t remainder = 0;
        for (std::size_t i = words.size(); i-- > 0;) {
            remainder = (remainder << 32U) | words[i];
            words[i] = static_cast<std::uint32_t>(remainder / 10U);
            remainder %= 10U;
        }
        buffer[--start] = static_cast<char>('0' + remainder);
    } while (words != detail::decimal_words{});
    std::string_view const digits(buffer.data(), buffer.size());
    detail::append_decimal(out, start == 0 ? std::string_view("0") : digits.substr(start),
                           exponent);
    return out;
}

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_DECIMAL128_TEXT_HPP
