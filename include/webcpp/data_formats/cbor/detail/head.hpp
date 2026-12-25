// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_HEAD_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_HEAD_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace webcpp::data_formats::cbor::detail {

/** Give the preferred head of a definite item to a receiver as an array of its exact size.

    RFC 8949, the CBOR specification, starts every data item with a head: an
    initial byte holding the major type in its three high bits, then the
    argument in the shortest of five widths (section 4.1, preferred
    serialization). An unsigned integer 23 is `17`, 24 is `18 18`, 500 is
    `19 01 f4`; a text string of five bytes starts with `65`.
    @tparam Receiver Callable accepting `std::array<std::uint8_t, N> const&` for N of 1, 2, 3, 5
        and 9, with one return type.
    @param major Major type 0 to 7.
    @param argument Unsigned argument.
    @param receive Receiver of the head.
    @return What the receiver returns.
*/
template <class Receiver>
constexpr decltype(auto) with_head(std::uint8_t major, std::uint64_t argument, Receiver&& receive) {
    auto const initial = [major](unsigned additional) {
        return static_cast<std::uint8_t>((static_cast<unsigned>(major) << 5U) | additional);
    };
    auto const byte = [argument](unsigned shift) {
        return static_cast<std::uint8_t>(argument >> shift);
    };
    if (argument < 24) {
        return std::forward<Receiver>(receive)(
            std::array<std::uint8_t, 1>{initial(static_cast<unsigned>(argument))});
    }
    if (argument <= 0xff) {
        return std::forward<Receiver>(receive)(std::array<std::uint8_t, 2>{initial(24), byte(0)});
    }
    if (argument <= 0xffff) {
        return std::forward<Receiver>(receive)(
            std::array<std::uint8_t, 3>{initial(25), byte(8), byte(0)});
    }
    if (argument <= 0xffffffffULL) {
        return std::forward<Receiver>(receive)(
            std::array<std::uint8_t, 5>{initial(26), byte(24), byte(16), byte(8), byte(0)});
    }
    return std::forward<Receiver>(receive)(std::array<std::uint8_t, 9>{
        initial(27),
        byte(56),
        byte(48),
        byte(40),
        byte(32),
        byte(24),
        byte(16),
        byte(8),
        byte(0),
    });
}

/** The size of the preferred head of a definite item.
    @param argument Unsigned argument.
    @return 1, 2, 3, 5 or 9.
*/
[[nodiscard]] constexpr std::size_t head_size(std::uint64_t argument) noexcept {
    return with_head(0, argument, [](auto const& head) { return head.size(); });
}

/** Give the encoding of a float to a receiver as an array of its exact size.

    A float is major type 7 with its IEEE 754 bits in network byte order
    after the initial byte: `f9` and two bytes for binary16, `fa` and four
    for binary32, `fb` and eight for binary64. 1.5 as binary16 is `f9 3e 00`.
    @tparam Receiver Callable accepting `std::array<std::uint8_t, N> const&` for N of 3, 5 and 9,
        with one return type.
    @param value Width and bits, with unused bits zero.
    @param receive Receiver of the encoding.
    @return What the receiver returns.
*/
template <class Receiver>
constexpr decltype(auto) with_float(float_bits value, Receiver&& receive) {
    auto const byte = [bits = value.bits](unsigned shift) {
        return static_cast<std::uint8_t>(bits >> shift);
    };
    if (value.width == float_width::binary16) {
        return std::forward<Receiver>(receive)(std::array<std::uint8_t, 3>{0xf9, byte(8), byte(0)});
    }
    if (value.width == float_width::binary32) {
        return std::forward<Receiver>(receive)(
            std::array<std::uint8_t, 5>{0xfa, byte(24), byte(16), byte(8), byte(0)});
    }
    return std::forward<Receiver>(receive)(std::array<std::uint8_t, 9>{
        0xfb,
        byte(56),
        byte(48),
        byte(40),
        byte(32),
        byte(24),
        byte(16),
        byte(8),
        byte(0),
    });
}

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_HEAD_HPP
