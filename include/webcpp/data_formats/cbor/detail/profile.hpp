// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_PROFILE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_PROFILE_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <algorithm>
#include <optional>
#include <webcpp/data_formats/cbor/detail/header.hpp>
#include <webcpp/data_formats/cbor/detail/numeric.hpp>
#include <webcpp/data_formats/cbor/options.hpp>

namespace webcpp::data_formats::cbor::detail {
/** Narrows a finite binary64 bit pattern only when every significand bit is exact. */
inline std::optional<std::uint64_t> narrow_binary(std::uint64_t bits, unsigned fraction_width,
                                                  unsigned exponent_width, int bias) noexcept {
    const auto sign = (bits >> 63U) << (fraction_width + exponent_width);
    const auto exponent = static_cast<int>((bits >> 52U) & 0x7ffU);
    const auto fraction = bits & ((std::uint64_t{1} << 52U) - 1);
    if (exponent == 0) {
        if (fraction == 0) {
            return sign;
        }
        return std::nullopt;
    }
    if (exponent == 0x7ff) {
        if (fraction == 0) {
            return sign | (((std::uint64_t{1} << exponent_width) - 1) << fraction_width);
        }
        return std::nullopt;
    }
    const auto unbiased = exponent - 1023;
    if (unbiased > bias || unbiased < 1 - bias - static_cast<int>(fraction_width)) {
        return std::nullopt;
    }
    if (unbiased >= 1 - bias) {
        const auto shift = 52U - fraction_width;
        if ((fraction & ((std::uint64_t{1} << shift) - 1)) != 0) {
            return std::nullopt;
        }
        return sign | (static_cast<std::uint64_t>(unbiased + bias) << fraction_width) |
               (fraction >> shift);
    }
    const auto shift =
        static_cast<unsigned>(52 - static_cast<int>(fraction_width) + 1 - bias - unbiased);
    const auto significand = (std::uint64_t{1} << 52U) | fraction;
    if ((significand & ((std::uint64_t{1} << shift) - 1)) != 0) {
        return std::nullopt;
    }
    return sign | (significand >> shift);
}

/** Selects the shortest exact IEEE encoding and the library's single quiet NaN. */
inline float_bits preferred_float(float_bits value) noexcept {
    const auto wide = binary64_bits(value);
    if ((wide & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL &&
        (wide & 0x000fffffffffffffULL) != 0) {
        return {.width = float_width::binary16, .bits = 0x7e00};
    }
    if (auto half = narrow_binary(wide, 10, 5, 15)) {
        return {.width = float_width::binary16, .bits = *half};
    }
    if (auto single = narrow_binary(wide, 23, 8, 127)) {
        return {.width = float_width::binary32, .bits = *single};
    }
    return {.width = float_width::binary64, .bits = wide};
}

/** Reports whether the runtime limits of an encoding fit the fixed capacities.

    Every writer asks this before its first byte: the encoder, which reports
    invalid_options, and a writer that leaves such options to the encoder.
    @tparam Traits Fixed storage and diagnostic capacities.
    @param options Runtime profile and limits.
    @return True when the depth limit and the tag limit are within the traits.
*/
template <class Traits>
[[nodiscard]] constexpr bool supported_limits(encode_options const& options) noexcept {
    return options.max_depth.value_or(Traits::max_depth) <= Traits::max_depth &&
           options.max_tags_per_item.value_or(Traits::max_tags_per_item) <=
               Traits::max_tags_per_item;
}

/** The largest number of open arrays and maps of an encoding.
    @tparam Traits Fixed storage and diagnostic capacities.
    @param options Runtime limits.
    @return The requested depth, or the capacity of the traits when none is requested.
*/
template <class Traits>
[[nodiscard]] constexpr std::size_t depth_limit(encode_options const& options) noexcept {
    return options.max_depth.value_or(Traits::max_depth);
}

/** Reports whether the key workspace has room for one more span of an open key.

    Under a deterministic profile every open map that captures the key keeps
    its own copy, beside the keys still held for a comparison, so the span has
    to fit once per capturing map into the bytes that are free. With a
    workspace of 8 bytes of which 3 are held, a span of 2 bytes fits two
    capturing maps and a span of 3 bytes does not.
    @param size Bytes of the span.
    @param capacity Bytes of the workspace.
    @param held Bytes of every key the workspace holds, at most the capacity.
    @param captures Maps that capture the span, at least one.
    @return True when the span fits.
*/
[[nodiscard]] constexpr bool key_fits(std::size_t size, std::size_t capacity, std::size_t held,
                                      std::size_t captures = 1) noexcept {
    return size <= (capacity - held) / captures;
}

/** Orders complete preferred key encodings under the explicitly selected RFC profile. */
template <class Left, class Right>
inline int compare_keys(Left const& left, Right const& right, encoding_profile profile) noexcept {
    if (profile == encoding_profile::rfc8949_length_first && left.size() != right.size()) {
        return left.size() < right.size() ? -1 : 1;
    }
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    const auto common = (std::min)(left.size(), right.size());
    for (std::size_t i = 0; i < common; ++i) {
        const auto a = left[i];
        const auto b = right[i];
        if (input_failed(left) || input_failed(right)) {
            return 0;
        }
        if (a != b) {
            return a < b ? -1 : 1;
        }
    }
    if (left.size() == right.size()) {
        return 0;
    }
    return left.size() < right.size() ? -1 : 1;
}

/** Checks shortest nonfloating arguments in an already recognized header. */
template <class Input>
inline bool preferred_argument(Input const& input, std::size_t position) noexcept {
    const auto additional = input[position] & 31U;
    if (additional < 24) {
        return true;
    }
    if (additional == 24) {
        return input[position + 1] >= 24;
    }
    const std::size_t size = std::size_t{1} << (additional - 24U);
    for (std::size_t i = 1; i <= size / 2; ++i) {
        if (input[position + i] != 0) {
            return true;
        }
    }
    return false;
}

/** Checks all leading tags and the terminal header without charging a second item visit. */
template <class Input>
inline bool preferred_header(Input const& input, header const& value) noexcept {
    if (value.indefinite) {
        return false;
    }
    std::size_t tag = value.start;
    while (tag < value.type_offset) {
        if (!preferred_argument(input, tag)) {
            return false;
        }
        const auto additional = input[tag] & 31U;
        tag += additional < 24 ? 1 : 1 + (std::size_t{1} << (additional - 24U));
    }
    if (value.major != 7) {
        return preferred_argument(input, value.type_offset);
    }
    if (value.additional >= 25 && value.additional <= 27) {
        const auto original = value.floating();
        const auto preferred = preferred_float(original);
        return preferred.width == original.width && preferred.bits == original.bits;
    }
    return true;
}
}  // namespace webcpp::data_formats::cbor::detail
#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_PROFILE_HPP
