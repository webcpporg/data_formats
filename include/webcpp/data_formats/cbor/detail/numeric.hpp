// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_NUMERIC_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_NUMERIC_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/types.hpp>

#include <bit>

namespace webcpp::data_formats::cbor::detail {

/** Widens IEEE fields to binary64 with integer operations, including NaN payload bits. */
inline std::uint64_t widen_binary(std::uint64_t bits, unsigned fraction_width,
                                  unsigned exponent_width, int bias) noexcept {
    const auto fraction_mask = (std::uint64_t{1} << fraction_width) - 1;
    const auto exponent_mask = (std::uint64_t{1} << exponent_width) - 1;
    const auto sign = (bits >> (fraction_width + exponent_width)) << 63U;
    const auto fraction = bits & fraction_mask;
    const auto exponent = (bits >> fraction_width) & exponent_mask;
    if (exponent == exponent_mask) {
        return sign | (std::uint64_t{0x7ff} << 52U) | (fraction << (52U - fraction_width));
    }
    if (exponent != 0) {
        const auto widened = exponent + 1023U - static_cast<std::uint64_t>(bias);
        return sign | (widened << 52U) | (fraction << (52U - fraction_width));
    }
    if (fraction == 0) {
        return sign;
    }
    const auto highest = (std::bit_width(fraction) - 1U);
    const auto widened =
        std::uint64_t{1024} + highest - static_cast<std::uint64_t>(bias) - fraction_width;
    return sign | (widened << 52U) |
           ((fraction ^ (std::uint64_t{1} << highest)) << (52U - highest));
}

/** Returns an exact binary64 representation without using a floating-point register. */
inline std::uint64_t binary64_bits(float_bits value) noexcept {
    switch (value.width) {
        case float_width::binary16: return widen_binary(value.bits, 10, 5, 15);
        case float_width::binary32: return widen_binary(value.bits, 23, 8, 127);
        case float_width::binary64: return value.bits;
    }
    return 0;
}

/** Checks unused payload bits and the width discriminator. */
inline bool valid_float_bits(float_bits value) noexcept {
    switch (value.width) {
        case float_width::binary16: return value.bits <= 0xffffU;
        case float_width::binary32: return value.bits <= 0xffffffffULL;
        case float_width::binary64: return true;
    }
    return false;
}

/** Explicitly converts a checked floating representation to a native double. */
inline double as_double(float_bits value) noexcept {
    static_assert(sizeof(double) == sizeof(std::uint64_t));
    return std::bit_cast<double>(binary64_bits(value));
}

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_NUMERIC_HPP
