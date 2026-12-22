// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_DOCUMENT_NUMBER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_DOCUMENT_NUMBER_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <bit>
#include <limits>
#include <optional>
#include <span>
#include <webcpp/data_formats/cbor/detail/numeric.hpp>
#include <webcpp/data_formats/cbor/diagnostic.hpp>
#include <webcpp/document/number.hpp>
#include <webcpp/document/traits.hpp>

namespace webcpp::data_formats::cbor::detail {
/** Caller-bounded little-endian decimal coefficient used before precision is
 * known. */
struct document_coefficient {
    /** Caller-owned little-endian decimal digit storage. */
    std::span<std::uint8_t> digits;
    /** Number of significant coefficient digits. */
    std::size_t size{};

    /** Multiplies the coefficient and adds one small nonnegative value without
     * truncation. */
    bool multiply_add(unsigned multiplier, unsigned carry) {
        for (std::size_t i = 0; i < size; ++i) {
            const auto value = (static_cast<unsigned>(digits[i]) * multiplier) + carry;
            digits[i] = static_cast<std::uint8_t>(value % 10);
            carry = value / 10;
        }
        while (carry != 0) {
            if (size == digits.size()) {
                return false;
            }
            digits[size++] = static_cast<std::uint8_t>(carry % 10);
            carry /= 10;
        }
        return true;
    }

    /** Imports a native argument without relying on a larger integer type. */
    bool assign(std::uint64_t value) {
        size = 0;
        while (value != 0) {
            if (size == digits.size()) {
                return false;
            }
            digits[size++] = static_cast<std::uint8_t>(value % 10);
            value /= 10;
        }
        return true;
    }

    /** Normalizes trailing zeros only after the complete coefficient and exponent
     * are known. */
    [[nodiscard]] std::optional<webcpp::document::decimal_digits> normalized(
        bool negative, std::int64_t exponent) const {
        webcpp::document::decimal_digits result;
        if (size == 0) {
            return result;
        }
        std::size_t zeros = 0;
        while (zeros < size && digits[zeros] == 0) {
            ++zeros;
        }
        if (size - zeros > result.digits.size()) {
            return {};
        }
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (size > static_cast<std::size_t>((std::numeric_limits<std::int64_t>::max)())) {
            return {};
        }
        if (exponent >
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            (std::numeric_limits<std::int64_t>::max)() - static_cast<std::int64_t>(size)) {
            return {};
        }
        const auto point = exponent + static_cast<std::int64_t>(size);
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (point < (std::numeric_limits<std::int32_t>::min)() ||
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            point > (std::numeric_limits<std::int32_t>::max)()) {
            return {};
        }
        result.negative = negative;
        result.point = static_cast<std::int32_t>(point);
        result.count = static_cast<std::uint32_t>(size - zeros);
        for (std::size_t i = 0; i < result.count; ++i) {
            result.digits[i] = static_cast<char>('0' + digits[size - 1 - i]);
        }
        return result;
    }
};

/** Compares canonical decimal values rather than their rounded display strings.
 */
inline bool same_document_digits(webcpp::document::decimal_digits const& a,
                                 webcpp::document::decimal_digits const& b) {
    return a.negative == b.negative && a.count == b.count && a.point == b.point &&
           std::equal(a.digits.begin(), a.digits.begin() + a.count, b.digits.begin());
}

/** Expands the exact IEEE rational with integer arithmetic; no decimal sees a
 * double. */
inline std::optional<webcpp::document::decimal_digits> exact_binary_digits(float_bits value) {
    const auto bits = binary64_bits(value);
    const auto exponent = static_cast<int>((bits >> 52U) & 0x7ffU);
    if (exponent == 0x7ff) {
        return {};
    }
    std::uint64_t significand = bits & 0xfffffffffffffULL;
    int power = exponent == 0 ? -1074 : exponent - 1075;
    if (exponent != 0) {
        significand |= std::uint64_t{1} << 52U;
    }
    if (significand == 0) {
        return webcpp::document::decimal_digits{};
    }
    // 2^-1074 needs 751 decimal coefficient digits; the fixed bound covers all
    // binary64 inputs.
    std::array<std::uint8_t, 800> storage{};
    document_coefficient coefficient{.digits = storage};
    while (power < 0 && (significand & 1U) == 0) {
        significand >>= 1U;
        ++power;
    }
    if (!coefficient.assign(significand)) {
        return {};
    }
    const int decimal_exponent = power < 0 ? power : 0;
    for (int n = 0; n < (power < 0 ? -power : power); ++n) {
        if (!coefficient.multiply_add(power < 0 ? 5U : 2U, 0)) {
            return {};
        }
    }
    return coefficient.normalized((bits >> 63U) != 0, decimal_exponent);
}

/** Converts a normalized exact decimal into a configured number and checks for
 * rounding. */
template <class Number>
std::optional<Number> exact_document_number(webcpp::document::decimal_digits const& digits) {
    using codec = webcpp::document::number_codec<Number>;
    auto converted = codec::from_digits(digits);
    if (!converted) {
        return {};
    }
    if constexpr (std::same_as<Number, double>) {
        const auto exact =
            exact_binary_digits({float_width::binary64, std::bit_cast<std::uint64_t>(*converted)});
        if (!exact || !same_document_digits(digits, *exact)) {
            return {};
        }
    } else {
        if (!codec::finite(*converted) ||
            !same_document_digits(digits, codec::digits(*converted))) {
            return {};
        }
    }
    return *converted;
}

/** Encodes a signed native value using CBOR's negative argument without
 * overflow. */
template <class Encoder>
auto write_document_integer(Encoder& encoder, std::int64_t value) {
    return value < 0 ? encoder.negative_integer(static_cast<std::uint64_t>(-(value + 1)))
                     : encoder.unsigned_integer(static_cast<std::uint64_t>(value));
}

/** Finds an exact native CBOR integer, including the negative endpoint -2^64.
 */
inline std::optional<integer> document_native_integer(
    webcpp::document::decimal_digits const& digits) {
    if (auto value = webcpp::document::to_int64(digits)) {
        return integer{
            .negative = *value < 0,
            .argument = *value < 0 ? static_cast<std::uint64_t>(-(*value + 1))
                                   : static_cast<std::uint64_t>(*value),
        };
    }
    if (auto value = webcpp::document::to_uint64(digits)) {
        return integer{.negative = false, .argument = *value};
    }
    if (!digits.negative) {
        return {};
    }
    auto magnitude = digits;
    magnitude.negative = false;
    if (auto value = webcpp::document::to_uint64(magnitude)) {
        return integer{.negative = true, .argument = *value - 1};
    }
    if (digits.point == 20 &&
        std::string_view(digits.digits.data(), digits.count) == "18446744073709551616") {
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        return integer{.negative = true, .argument = (std::numeric_limits<std::uint64_t>::max)()};
    }
    return {};
}

/** Little-endian native/bignum argument for a normalized decimal coefficient.
 */
struct document_magnitude {
    /** Fixed storage for the encoded bytes. */
    std::array<std::uint8_t, 16> bytes{};
    /** Number of initialized encoded bytes. */
    std::size_t size{};
};

/** Converts at most 34 decimal digits using bounded integer arithmetic. */
inline document_magnitude document_decimal_magnitude(
    webcpp::document::decimal_digits const& digits) {
    // 34 decimal digits fit in 113 bits. The little-endian result.bytes remains
    // integer-only.
    document_magnitude result{};
    for (std::size_t i = 0; i < digits.count; ++i) {
        auto carry = static_cast<unsigned>(digits.digits[i] - '0');
        for (std::size_t j = 0; j < result.size; ++j) {
            const auto next = (static_cast<unsigned>(result.bytes[j]) * 10U) + carry;
            result.bytes[j] = static_cast<std::uint8_t>(next & 255U);
            carry = next >> 8U;
        }
        while (carry != 0) {
            result.bytes[result.size++] = static_cast<std::uint8_t>(carry & 255U);
            carry >>= 8U;
        }
    }
    if (digits.negative && result.size != 0) {
        std::size_t at = 0;
        while (result.bytes[at] == 0) {
            result.bytes[at++] = 255;
        }
        --result.bytes[at];
        while (result.size != 0 && result.bytes[result.size - 1] == 0) {
            --result.size;
        }
    }
    return result;
}

/** Emits an exact normalized decimal as a native integer or tag 4 with a
 * native/bignum mantissa. */
template <class Encoder>
basic_result<void, typename Encoder::traits_type> write_document_decimal(
    Encoder& encoder, webcpp::document::decimal_digits const& digits, bool prefer_integer) {
    if (prefer_integer) {
        if (const auto value = document_native_integer(digits)) {
            return value->negative ? encoder.negative_integer(value->argument)
                                   : encoder.unsigned_integer(value->argument);
        }
    }
    auto result = encoder.tag(4);
    if (!result) {
        return result.error();
    }
    result = encoder.begin_array(2);
    if (!result) {
        return result.error();
    }
    result =
        write_document_integer(encoder, static_cast<std::int64_t>(digits.point) - digits.count);
    if (!result) {
        return result.error();
    }
    auto coefficient = document_decimal_magnitude(digits);
    auto& magnitude = coefficient.bytes;
    const auto used = coefficient.size;
    if (used <= 8) {
        std::uint64_t argument = 0;
        for (std::size_t i = used; i != 0; --i) {
            argument = (argument << 8U) | magnitude[i - 1];
        }
        result = digits.negative ? encoder.negative_integer(argument)
                                 : encoder.unsigned_integer(argument);
    } else {
        result = encoder.tag(digits.negative ? 3 : 2);
        if (!result) {
            return result.error();
        }
        std::reverse(magnitude.begin(), magnitude.begin() + static_cast<std::ptrdiff_t>(used));
        result = encoder.bytes(bytes_view(magnitude).first(used));
    }
    if (!result) {
        return result.error();
    }
    return encoder.end_array();
}
}  // namespace webcpp::data_formats::cbor::detail
#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_DOCUMENT_NUMBER_HPP
