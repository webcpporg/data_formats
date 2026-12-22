// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VIEWS_SEMANTIC_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VIEWS_SEMANTIC_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <limits>
#include <webcpp/data_formats/cbor/view.hpp>

namespace webcpp::data_formats::cbor::detail {
/** Constructs semantic descriptors only after public factories validate their shape. */
struct semantic_access;

/** Returns an owned conversion diagnostic at the original semantic item's location. */
template <class Traits>
basic_diagnostic<Traits> semantic_error(views::basic_item_view<Traits> const& item, errc code) {
    auto const& state = view_access::get(item);
    return prefix_path(
        failure<Traits>(code, error_stage::conversion, state.value.type_offset, state.value.start),
        state.ancestry);
}

/** Requires one explicit semantic tag without silently discarding surrounding tags. */
template <class Traits>
bool sole_tag(views::basic_item_view<Traits> const& item, std::uint64_t number) noexcept {
    auto const tags = item.tags();
    auto first = tags.begin();
    if (first == tags.end() || *first != number) {
        return false;
    }
    return ++first == tags.end();
}
}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor::views {
/** A borrowed exact positive/negative CBOR bignum magnitude.
 @tparam Traits Fixed diagnostic and traversal capacities.
*/
template <class Traits = default_traits>
class basic_bignum_view {
    /** Original semantic item and validated magnitude descriptor. */
    basic_item_view<Traits> item_;
    basic_byte_string_view<Traits> magnitude_;
    bool negative_;
    friend struct detail::semantic_access;

    /** Binds validated components without allocating their content. */
    basic_bignum_view(basic_item_view<Traits> item, basic_byte_string_view<Traits> magnitude,
                      bool negative)
        : item_(item), magnitude_(magnitude), negative_(negative) {}

public:
    /** Reports whether tag 3 applies the mathematical value -1-magnitude.
     @return True for the negative bignum tag.
    */
    [[nodiscard]] bool negative() const noexcept { return negative_; }

    /** Returns the borrowed unsigned big-endian magnitude.
     @return A definite or fragmented byte-string view.
    */
    [[nodiscard]] basic_byte_string_view<Traits> magnitude() const noexcept { return magnitude_; }

    /** Converts the magnitude to the full native CBOR sign/argument range.
     @return Exact sign/argument, or number_out_of_range without truncation.
    */
    [[nodiscard]] basic_result<integer, Traits> as_integer() const {
        std::uint64_t value = 0;
        for (auto const& chunk : magnitude_.chunks()) {
            if (!chunk) {
                return chunk.error();
            }
            for (auto const byte : *chunk) {
                // NOLINTNEXTLINE(readability-redundant-parentheses)
                if (value > ((std::numeric_limits<std::uint64_t>::max)() >> 8U)) {
                    return detail::semantic_error(item_, errc::number_out_of_range);
                }
                value = (value << 8U) | byte;
            }
        }
        return integer{.negative = negative_, .argument = value};
    }

    /** Converts a nonnegative bignum exactly.
     @return An unsigned value or an explicit range diagnostic.
    */
    [[nodiscard]] basic_result<std::uint64_t, Traits> as_uint64() const {
        const auto value = as_integer();
        if (!value) {
            return value.error();
        }
        if (value->negative) {
            return detail::semantic_error(item_, errc::number_out_of_range);
        }
        return value->argument;
    }

    /** Converts a bignum to a signed value without floating-point intermediates.
     @return An exact signed value or an explicit range diagnostic.
    */
    [[nodiscard]] basic_result<std::int64_t, Traits> as_int64() const {
        const auto value = as_integer();
        if (!value) {
            return value.error();
        }
        if (value->argument >
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
            return detail::semantic_error(item_, errc::number_out_of_range);
        }
        const auto argument = static_cast<std::int64_t>(value->argument);
        return value->negative ? -1 - argument : argument;
    }
};

/** Exact borrowed exponent/mantissa components of a decimal fraction or bigfloat.
 @tparam Traits Fixed diagnostic and traversal capacities.
*/
template <class Traits = default_traits>
class basic_fraction_view {
    /** Independently valid descriptors with their original paths and tag chains. */
    basic_item_view<Traits> exponent_, mantissa_;
    /** Mathematical radix, ten for tag 4 or two for tag 5. */
    unsigned radix_;
    friend struct detail::semantic_access;

    /** Binds validated components without inventing a finite precision number model. */
    basic_fraction_view(basic_item_view<Traits> exponent, basic_item_view<Traits> mantissa,
                        unsigned radix)
        : exponent_(exponent), mantissa_(mantissa), radix_(radix) {}

public:
    /** Returns the native CBOR integer exponent.
     @return Its exact view, retaining full signed/unsigned wire range.
    */
    [[nodiscard]] basic_item_view<Traits> exponent() const noexcept { return exponent_; }

    /** Returns the native integer or tagged bignum mantissa.
     @return Its exact view without binary floating conversion.
    */
    [[nodiscard]] basic_item_view<Traits> mantissa() const noexcept { return mantissa_; }

    /** Returns the scaling radix.
     @return Ten for a decimal fraction or two for a bigfloat.
    */
    [[nodiscard]] unsigned radix() const noexcept { return radix_; }
};

/** Default-capacity exact bignum descriptor. */
using bignum_view = basic_bignum_view<>;
/** Default-capacity exact fractional component descriptor. */
using fraction_view = basic_fraction_view<>;
}  // namespace webcpp::data_formats::cbor::views

namespace webcpp::data_formats::cbor::detail {
/** Central construction bridge for validated semantic descriptors. */
struct semantic_access {
    /** Constructs one checked bignum view. */
    template <class Traits>
    static auto bignum(views::basic_item_view<Traits> item,
                       views::basic_byte_string_view<Traits> magnitude, bool negative) {
        return views::basic_bignum_view<Traits>(item, magnitude, negative);
    }

    /** Constructs checked exact fractional components. */
    template <class Traits>
    static auto fraction(views::basic_item_view<Traits> exponent,
                         views::basic_item_view<Traits> mantissa, unsigned radix) {
        return views::basic_fraction_view<Traits>(exponent, mantissa, radix);
    }
};

/** Validates and exposes the components of a selected fractional semantic tag. */
template <class Traits>
basic_result<views::basic_fraction_view<Traits>, Traits> fraction_components(
    views::basic_item_view<Traits> item, std::uint64_t tag, unsigned radix) {
    if (!sole_tag(item, tag)) {
        return semantic_error(item, errc::invalid_tag_content);
    }
    validation_options validation;
    validation.known_tags = true;
    const auto valid = item.validate(validation);
    if (!valid) {
        return valid.error();
    }
    const auto array = item.as_array();
    if (!array) {
        return array.error();
    }
    const auto exponent = array->at(0);
    const auto mantissa = array->at(1);
    if (!exponent) {
        return exponent.error();
    }
    if (!mantissa) {
        return mantissa.error();
    }
    return semantic_access::fraction(*exponent, *mantissa, radix);
}
}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor::views {
/** Recognizes one bignum semantic tag and validates its complete magnitude.
 @tparam Traits The input descriptor's capacity policy.
 @param item The item carrying exactly tag 2 or tag 3.
 @return A borrowed exact bignum view or a shape/structure diagnostic.
*/
template <class Traits>
[[nodiscard]] basic_result<basic_bignum_view<Traits>, Traits> as_bignum(
    basic_item_view<Traits> item) {
    const bool negative = detail::sole_tag(item, 3);
    if (!negative && !detail::sole_tag(item, 2)) {
        return detail::semantic_error(item, errc::invalid_tag_content);
    }
    const auto valid = item.validate();
    if (!valid) {
        return valid.error();
    }
    const auto magnitude = item.as_bytes();
    if (!magnitude) {
        return magnitude.error();
    }
    return detail::semantic_access::bignum(item, *magnitude, negative);
}

/** Validates a tag-4 decimal fraction and exposes its exact components.
 @tparam Traits The input descriptor's capacity policy.
 @param item An item carrying exactly tag 4.
 @return Exponent and mantissa views without precision loss.
*/
template <class Traits>
[[nodiscard]] basic_result<basic_fraction_view<Traits>, Traits> as_decimal_fraction(
    basic_item_view<Traits> item) {
    return detail::fraction_components(item, 4, 10);
}

/** Validates a tag-5 bigfloat and exposes its exact components.
 @tparam Traits The input descriptor's capacity policy.
 @param item An item carrying exactly tag 5.
 @return Exponent and mantissa views without native floating conversion.
*/
template <class Traits>
[[nodiscard]] basic_result<basic_fraction_view<Traits>, Traits> as_bigfloat(
    basic_item_view<Traits> item) {
    return detail::fraction_components(item, 5, 2);
}
}  // namespace webcpp::data_formats::cbor::views
#endif  // WEBCPP_DATA_FORMATS_CBOR_VIEWS_SEMANTIC_HPP
