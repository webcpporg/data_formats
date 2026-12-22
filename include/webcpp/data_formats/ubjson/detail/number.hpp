// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_DETAIL_NUMBER_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_DETAIL_NUMBER_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/utf8.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::ubjson::detail {

/** The JSON number grammar of RFC 8259 section 6, resumable at any byte.

    number = [ "-" ] int [ frac ] [ exp ]; int = "0" / digit1-9 *digit;
    frac = "." 1*digit; exp = ("e" / "E") [ "-" / "+" ] 1*digit.
    No whitespace, no "+" sign, no leading zero, no bare dot, no NaN or
    Infinity. Being ASCII, an accepted text is also valid UTF-8.
*/
class number_grammar {
    enum class state : std::uint8_t {
        start,
        sign,
        zero,
        integer,
        dot,
        fraction,
        exponent,
        exponent_sign,
        exponent_digits,
        // Not a state of a number: the grammar refuses the character.
        refused,
    };

    state state_{};
    bool integral_{true};

    static constexpr bool digit(unsigned char c) noexcept { return c >= '0' && c <= '9'; }

    static constexpr bool exponent_mark(unsigned char c) noexcept { return c == 'e' || c == 'E'; }

    // The state after c in the integer part: start, sign, zero or integer.
    static constexpr state after_integer_part(state from, unsigned char c) noexcept {
        if (from == state::start && c == '-') {
            return state::sign;
        }
        if (from == state::start || from == state::sign) {
            if (c == '0') {
                return state::zero;
            }
            return digit(c) ? state::integer : state::refused;
        }
        // No digit follows a leading zero.
        if (from == state::integer && digit(c)) {
            return state::integer;
        }
        if (c == '.') {
            return state::dot;
        }
        return exponent_mark(c) ? state::exponent : state::refused;
    }

    // The state after c in the fraction: dot or fraction.
    static constexpr state after_fraction(state from, unsigned char c) noexcept {
        if (digit(c)) {
            return state::fraction;
        }
        return from == state::fraction && exponent_mark(c) ? state::exponent : state::refused;
    }

    // The state after c in the exponent: exponent, exponent_sign or exponent_digits.
    static constexpr state after_exponent(state from, unsigned char c) noexcept {
        if (digit(c)) {
            return state::exponent_digits;
        }
        return from == state::exponent && (c == '+' || c == '-') ? state::exponent_sign
                                                                 : state::refused;
    }

    // The state after c, or refused where the grammar admits no such character.
    static constexpr state next(state from, unsigned char c) noexcept {
        switch (from) {
            case state::start:
            case state::sign:
            case state::zero:
            case state::integer: return after_integer_part(from, c);
            case state::dot:
            case state::fraction: return after_fraction(from, c);
            case state::exponent:
            case state::exponent_sign:
            case state::exponent_digits: return after_exponent(from, c);
            case state::refused: break;
        }
        return state::refused;
    }

public:
    /** Start a new number. */
    void reset() noexcept { *this = {}; }

    /** Check one fragment after the previous ones.
        @param part Next characters.
        @return Index of the first character the grammar refuses, or no_error.
    */
    std::size_t feed(byte_view part) noexcept {
        for (std::size_t i = 0; i < part.size(); ++i) {
            auto const to = next(state_, std::to_integer<unsigned char>(part[i]));
            if (to == state::refused) {
                return i;
            }
            // A fraction or an exponent makes the spelling non-integral.
            if (to == state::dot || to == state::exponent) {
                integral_ = false;
            }
            state_ = to;
        }
        return no_error;
    }

    /** Whether the text so far is a complete number. */
    [[nodiscard]] bool accepting() const noexcept {
        return state_ == state::zero || state_ == state::integer || state_ == state::fraction ||
               state_ == state::exponent_digits;
    }

    /** Whether the text so far has neither fraction nor exponent. */
    [[nodiscard]] bool integral() const noexcept { return integral_; }
};

/** Check a complete number text.
    @param text Characters to check.
    @return Index of the first refused character (the size for a truncated
    number, including an empty text), or no_error.
*/
[[nodiscard]] inline std::size_t check_number(std::string_view text) noexcept {
    number_grammar g;
    auto const bad = g.feed(as_bytes(text));
    if (bad != no_error) {
        return bad;
    }
    return g.accepting() ? no_error : text.size();
}

/** Whether a valid number text is spelled without fraction or exponent.
    @param text A text accepted by check_number.
    @return True for an integral spelling.
*/
[[nodiscard]] inline bool integral_spelling(std::string_view text) noexcept {
    return text.find_first_of(".eE") == std::string_view::npos;
}

/** The sign, the significant digits and the scale of a valid JSON number.

    The digits are those of the integer part followed by those of the
    fraction; the value is their decimal reading times ten to the exponent.
*/
struct decimal_number {
    /** Whether the text starts with a minus sign. */
    bool negative{};
    /** The digits before the dot. */
    std::string_view integer_digits;
    /** The digits after the dot, possibly none. */
    std::string_view fraction_digits;
    /** The exponent of the last digit, saturated in magnitude. */
    std::int64_t exponent{};

    /** The number of digits.
        @return The integer and fraction digit counts together.
    */
    [[nodiscard]] std::size_t size() const noexcept {
        return integer_digits.size() + fraction_digits.size();
    }

    /** A digit of the integer part followed by the fraction.
        @param k Index below size().
        @return The digit character.
    */
    [[nodiscard]] char digit(std::size_t k) const noexcept {
        return k < integer_digits.size() ? integer_digits[k]
                                         : fraction_digits[k - integer_digits.size()];
    }
};

/** The end of the run of decimal digits that starts at an index.
    @param text Characters.
    @param i Index of the first character of the run.
    @return Index of the first character after the run.
*/
[[nodiscard]] inline std::size_t digits_end(std::string_view text, std::size_t i) noexcept {
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        ++i;
    }
    return i;
}

/** Read the exponent of a number, the characters after its e or E.

    Beyond the bound only its sign matters. The bound exceeds any digit count
    a text can hold, so trailing zeros never turn a saturated negative
    exponent positive, and bound * 10 + 9 fits int64.
    @param text An optional sign and at least one digit.
    @return The exponent, saturated in magnitude.
*/
[[nodiscard]] inline std::int64_t saturated_exponent(std::string_view text) noexcept {
    constexpr std::int64_t bound = 1'000'000'000'000'000;
    std::size_t i = 0;
    bool negative = false;
    if (text[i] == '+' || text[i] == '-') {
        negative = text[i++] == '-';
    }
    std::int64_t exponent = 0;
    for (; i < text.size(); ++i) {
        exponent = (std::min)(bound, (exponent * 10) + (text[i] - '0'));
    }
    return negative ? -exponent : exponent;
}

/** Split a valid JSON number text into sign, digits and scale.
    @param text Characters accepted by check_number.
    @return Its parts, borrowing from text.
*/
[[nodiscard]] inline decimal_number split_number(std::string_view text) noexcept {
    decimal_number d;
    std::size_t i = 0;
    d.negative = text[0] == '-';
    if (d.negative) {
        ++i;
    }
    std::size_t const integer_end = digits_end(text, i);
    d.integer_digits = std::string_view(text.data() + i, integer_end - i);
    i = integer_end;
    if (i < text.size() && text[i] == '.') {
        std::size_t const fraction_end = digits_end(text, i + 1);
        d.fraction_digits = std::string_view(text.data() + i + 1, fraction_end - i - 1);
        i = fraction_end;
    }
    if (i < text.size()) {
        d.exponent = saturated_exponent(std::string_view(text.data() + i + 1, text.size() - i - 1));
    }
    d.exponent -= static_cast<std::int64_t>(d.fraction_digits.size());
    return d;
}

/** The value of digits times a power of ten, when it fits 64 bits.
    @param d Digits.
    @param first Index of the first significant digit.
    @param last Index after the last nonzero digit.
    @param exponent A non-negative power of ten.
    @return The magnitude, or nothing beyond 64 bits.
*/
[[nodiscard]] inline std::optional<std::uint64_t> scaled_magnitude(decimal_number const& d,
                                                                   std::size_t first,
                                                                   std::size_t last,
                                                                   std::int64_t exponent) noexcept {
    // The parentheses keep windows.h's max macro out.
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    constexpr auto top = (std::numeric_limits<std::uint64_t>::max)();
    std::uint64_t magnitude = 0;
    auto const push = [&](unsigned digit) {
        if (magnitude > (top - digit) / 10) {
            return false;
        }
        magnitude = (magnitude * 10) + digit;
        return true;
    };
    for (std::size_t k = first; k < last; ++k) {
        if (!push(static_cast<unsigned>(d.digit(k) - '0'))) {
            return std::nullopt;
        }
    }
    for (std::int64_t k = 0; k < exponent; ++k) {
        if (!push(0)) {
            return std::nullopt;
        }
    }
    return magnitude;
}

/** Give a magnitude its sign in an integer type.
    @tparam T Integral destination other than bool.
    @param magnitude Absolute value, nonzero when negative.
    @param negative Whether the value is below zero.
    @return The value, or integer_overflow when T cannot hold it.
*/
template <class T>
    requires std::integral<T> && (!std::same_as<T, bool>)
[[nodiscard]] boost::system::result<T> signed_magnitude(std::uint64_t magnitude,
                                                        bool negative) noexcept {
    if (!negative) {
        if (!std::in_range<T>(magnitude)) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(magnitude);
    }
    if constexpr (std::is_unsigned_v<T>) {
        return make_error_code(errc::integer_overflow);
    } else {
        // -magnitude fits iff magnitude - 1 <= max.
        using unsigned_type = std::make_unsigned_t<T>;
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        constexpr auto largest = static_cast<unsigned_type>((std::numeric_limits<T>::max)());
        auto const limit = static_cast<std::uint64_t>(largest) + 1;
        if (magnitude > limit) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(-static_cast<T>(magnitude - 1) - 1);
    }
}

/** Convert a JSON number text exactly to an integer type.

    The value, not the spelling, decides: "1.0", "10e-1" and "0.1e1" are 1.
    Nothing is rounded.
    @tparam T Integral destination other than bool.
    @param text Characters of a valid JSON number.
    @return The value; unsupported_value when it is not an integer;
    integer_overflow when T cannot hold it; invalid_number for a text the
    grammar refuses.
*/
template <class T>
    requires std::integral<T> && (!std::same_as<T, bool>)
[[nodiscard]] boost::system::result<T> number_to_integer(std::string_view text) noexcept {
    if (check_number(text) != no_error) {
        return make_error_code(errc::invalid_number);
    }
    auto const d = split_number(text);
    // The significant digits are those without leading or trailing zeros;
    // each trailing zero raises the exponent instead.
    std::size_t first = 0;
    std::size_t last = d.size();
    while (first < last && d.digit(first) == '0') {
        ++first;
    }
    if (first == last) {
        return T{0};
    }
    auto exponent = d.exponent;
    while (d.digit(last - 1) == '0') {
        --last;
        ++exponent;
    }
    if (exponent < 0) {
        return make_error_code(errc::unsupported_value);
    }
    // At most 20 decimal digits fit in 64 bits.
    if (static_cast<std::int64_t>(last - first) + exponent > 20) {
        return make_error_code(errc::integer_overflow);
    }
    auto const magnitude = scaled_magnitude(d, first, last, exponent);
    if (!magnitude) {
        return make_error_code(errc::integer_overflow);
    }
    return signed_magnitude<T>(*magnitude, d.negative);
}

/** An integer in the range of a generic integer event, -2^64 to 2^64-1. */
struct generic_integer {
    /** The value is -1 - argument when true, else argument. */
    bool negative{};
    /** The event's argument. */
    std::uint64_t argument{};
};

/** Read an integral spelling as a generic integer event would carry it.
    @param text Characters of a valid JSON number without fraction or
    exponent, an optional minus sign and digits.
    @return The sign and argument (zero for "-0"), or nothing beyond the
    range from -2^64 to 2^64-1.
*/
[[nodiscard]] inline std::optional<generic_integer> to_generic_integer(
    std::string_view text) noexcept {
    bool const negative = !text.empty() && text.front() == '-';
    auto digits = text;
    if (negative) {
        digits.remove_prefix(1);
    }
    digits.remove_prefix((std::min)(digits.find_first_not_of('0'), digits.size()));
    // The parentheses keep windows.h's max macro out.
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    constexpr auto top = (std::numeric_limits<std::uint64_t>::max)();
    std::uint64_t magnitude = 0;
    for (char const c : digits) {
        auto const d = static_cast<unsigned>(c - '0');
        if (magnitude > (top - d) / 10) {
            // Only -2^64 has a magnitude beyond 64 bits and an argument within them.
            if (negative && digits == "18446744073709551616") {
                return generic_integer{.negative = true, .argument = top};
            }
            return std::nullopt;
        }
        magnitude = (magnitude * 10) + d;
    }
    if (!negative || magnitude == 0) {
        return generic_integer{.negative = false, .argument = magnitude};
    }
    return generic_integer{.negative = true, .argument = magnitude - 1};
}

/** Spell an unsigned value in decimal.
    @param value Value.
    @param out Storage for at least 20 characters.
    @return Number of characters written.
*/
inline std::size_t spell_unsigned(std::uint64_t value, char* out) noexcept {
    std::array<char, 20> digits{};
    std::size_t n = 0;
    do {
        digits[n++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value != 0u);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = digits[n - 1 - i];
    }
    return n;
}

}  // namespace webcpp::data_formats::ubjson::detail

#endif  // WEBCPP_DATA_FORMATS_UBJSON_DETAIL_NUMBER_HPP
