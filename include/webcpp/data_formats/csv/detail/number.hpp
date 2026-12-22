// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_DETAIL_NUMBER_HPP
#define WEBCPP_DATA_FORMATS_CSV_DETAIL_NUMBER_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>

#include <boost/charconv/chars_format.hpp>
#include <boost/charconv/from_chars.hpp>
#include <boost/charconv/to_chars.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace webcpp::data_formats::csv {

/** An integer type a field converts to: every integral type except bool and the
    character types, which need an application convention.
    @tparam T Candidate type.
*/
template <class T>
concept integer_target =
    std::integral<T> && std::same_as<T, std::remove_cv_t<T>> && !std::same_as<T, bool> &&
    !std::same_as<T, char> && !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> &&
    !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

/** A floating type a field converts to: float or double, IEEE binary32 and binary64.
    @tparam T Candidate type.
*/
template <class T>
concept floating_target = std::same_as<T, float> || std::same_as<T, double>;

/** The two spellings of a boolean field.

    CSV has no boolean: a bool converts only through spellings the
    application chooses, compared as exact bytes. The default, two empty
    spellings, converts no bool at all: reading or writing one is
    unsupported_value. Two nonempty, different spellings select the
    conversion; any other pair is invalid_argument.
*/
struct bool_text {
    /** The text of true, for example `true` or `1`. */
    std::string_view true_text{};
    /** The text of false, for example `false` or `0`. */
    std::string_view false_text{};
};

namespace detail {

/** Storage for the text of a number: any integer up to 64 bits, or the shortest
    round-trip text of any double with its sign and exponent. */
using number_text = std::array<char, 32>;

/** Convert the complete text of a field to an exact integer.

    The grammar is an optional `-` followed by one decimal digit or more,
    nothing else: no `+`, no space, no locale, leading zeros allowed. A
    well-formed value outside the range of T is integer_overflow, which
    includes a negative value for an unsigned type; `-0` is zero.
    @tparam T Integer type.
    @param text Unescaped field text.
    @param out Assigned on success.
    @return success, type_mismatch or integer_overflow.
*/
template <integer_target T>
[[nodiscard]] errc parse_integer(std::string_view text, T& out) noexcept {
    bool const negative = text.starts_with('-');
    auto digits = text;
    if (negative) {
        digits.remove_prefix(1);
    }
    if (digits.empty() ||
        !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
        return errc::type_mismatch;
    }
    if constexpr (std::is_unsigned_v<T>) {
        if (negative) {
            if (std::ranges::all_of(digits, [](char c) { return c == '0'; })) {
                out = T{0};
                return errc::success;
            }
            return errc::integer_overflow;
        }
    }
    T value{};
    auto const r = boost::charconv::from_chars(text.data(), text.data() + text.size(), value, 10);
    if (r.ec == std::errc::result_out_of_range) {
        return errc::integer_overflow;
    }
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) {
        return errc::type_mismatch;
    }
    out = value;
    return errc::success;
}

/** The IEEE bits of a floating value.
    @tparam T float or double.
    @param v Value.
    @return Its bits, widened to 64.
*/
template <floating_target T>
[[nodiscard]] constexpr std::uint64_t bits_of(T v) noexcept {
    if constexpr (std::same_as<T, float>) {
        return std::bit_cast<std::uint32_t>(v);
    } else {
        return std::bit_cast<std::uint64_t>(v);
    }
}

/** Whether a NaN is the default quiet NaN of its type, with either sign.

    Only those two NaNs have a CSV spelling (`nan` and `-nan`); every other
    payload would be lost in text.
    @tparam T float or double.
    @param v A NaN.
    @return True for the two quiet NaNs without payload.
*/
template <floating_target T>
[[nodiscard]] constexpr bool plain_nan(T v) noexcept {
    if constexpr (std::same_as<T, float>) {
        auto const b = std::bit_cast<std::uint32_t>(v) & 0x7FFFFFFFU;
        return b == 0x7FC00000U;
    } else {
        auto const b = std::bit_cast<std::uint64_t>(v) & 0x7FFFFFFFFFFFFFFFULL;
        return b == 0x7FF8000000000000ULL;
    }
}

/** Convert the complete text of a field to a floating value, correctly rounded.

    The grammar is Boost.Charconv's general format, which has no `+` sign, no
    space and no locale: an optional `-`, digits with an optional point and
    an optional exponent. The non-finite spellings are exactly `inf`, `-inf`,
    `nan` and `-nan`. A value whose magnitude overflows or underflows T is
    unsupported_value: the text is legal but T cannot hold it.
    @tparam T float or double.
    @param text Unescaped field text.
    @param out Assigned on success.
    @return success, type_mismatch or unsupported_value.
*/
template <floating_target T>
[[nodiscard]] errc parse_floating(std::string_view text, T& out) noexcept {
    auto body = text;
    if (body.starts_with('-')) {
        body.remove_prefix(1);
    }
    if (body.empty()) {
        return errc::type_mismatch;
    }
    if (body == "inf" || body == "nan") {
        T const v = body == "inf" ? std::numeric_limits<T>::infinity()
                                  : std::numeric_limits<T>::quiet_NaN();
        out = body.size() == text.size() ? v : -v;
        return errc::success;
    }
    // Every other spelling starts with a digit or a point.
    if (body.front() != '.' && (body.front() < '0' || body.front() > '9')) {
        return errc::type_mismatch;
    }
    T value{};
    auto const r = boost::charconv::from_chars(text.data(), text.data() + text.size(), value,
                                               boost::charconv::chars_format::general);
    if (r.ptr != text.data() + text.size() ||
        (r.ec != std::errc{} && r.ec != std::errc::result_out_of_range)) {
        return errc::type_mismatch;
    }
    if (r.ec == std::errc::result_out_of_range) {
        return errc::unsupported_value;
    }
    out = value;
    return errc::success;
}

/** The decimal text of an integer.
    @tparam T Integer type.
    @param v Value.
    @param buffer Storage of the text.
    @return The text, a prefix of buffer.
*/
template <integer_target T>
[[nodiscard]] std::string_view format_integer(T v, number_text& buffer) noexcept {
    auto const r = boost::charconv::to_chars(buffer.data(), buffer.data() + buffer.size(), v, 10);
    return {buffer.data(), static_cast<std::size_t>(r.ptr - buffer.data())};
}

/** The shortest text that reads back as the same floating value.

    Finite values and infinities use Boost.Charconv's shortest round-trip
    form, `-0` included. The two plain quiet NaNs are `nan` and `-nan`; any
    other NaN is unsupported_value, because text cannot carry its payload.
    @tparam T float or double.
    @param v Value.
    @param buffer Storage of the text.
    @param text Set to the text, a prefix of buffer or a literal.
    @return success or unsupported_value.
*/
template <floating_target T>
[[nodiscard]] errc format_floating(T v, number_text& buffer, std::string_view& text) noexcept {
    if (std::isnan(v)) {
        if (!plain_nan(v)) {
            return errc::unsupported_value;
        }
        text = std::signbit(v) ? std::string_view("-nan") : std::string_view("nan");
        return errc::success;
    }
    auto const r = boost::charconv::to_chars(buffer.data(), buffer.data() + buffer.size(), v);
    if (r.ec != std::errc{}) {
        return errc::unsupported_value;
    }
    text = {buffer.data(), static_cast<std::size_t>(r.ptr - buffer.data())};
    return errc::success;
}

/** Check a pair of boolean spellings.
    @param b Spellings.
    @return success for two nonempty, different spellings or for two empty ones,
    invalid_argument otherwise.
*/
[[nodiscard]] constexpr errc validate(bool_text const& b) noexcept {
    if (b.true_text.empty() && b.false_text.empty()) {
        return errc::success;
    }
    if (b.true_text.empty() || b.false_text.empty() || b.true_text == b.false_text) {
        return errc::invalid_argument;
    }
    return errc::success;
}

/** Convert the complete text of a field to bool through the selected spellings.
    @param text Unescaped field text.
    @param b Spellings.
    @param out Assigned on success.
    @return success, type_mismatch for another text, unsupported_value
    without spellings, invalid_argument for an invalid pair.
*/
[[nodiscard]] constexpr errc parse_bool(std::string_view text, bool_text const& b,
                                        bool& out) noexcept {
    if (auto const e = validate(b); e != errc::success) {
        return e;
    }
    if (b.true_text.empty()) {
        return errc::unsupported_value;
    }
    if (text == b.true_text) {
        out = true;
        return errc::success;
    }
    if (text == b.false_text) {
        out = false;
        return errc::success;
    }
    return errc::type_mismatch;
}

/** The text of a bool through the selected spellings.
    @param v Value.
    @param b Spellings.
    @param text Set to the spelling.
    @return success, unsupported_value without spellings, invalid_argument for an invalid pair.
*/
[[nodiscard]] constexpr errc format_bool(bool v, bool_text const& b,
                                         std::string_view& text) noexcept {
    if (auto const e = validate(b); e != errc::success) {
        return e;
    }
    if (b.true_text.empty()) {
        return errc::unsupported_value;
    }
    text = v ? b.true_text : b.false_text;
    return errc::success;
}

}  // namespace detail

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_DETAIL_NUMBER_HPP
