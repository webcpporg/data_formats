// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_DETAIL_TEXT_HPP
#define WEBCPP_DATA_FORMATS_CSV_DETAIL_TEXT_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/options.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace webcpp::data_formats::csv::detail {

/** Incremental strict UTF-8 validation of bytes at or above 0x80.

    The state survives the end of an input chunk, so a sequence may straddle
    chunks. It never straddles a syntax byte: those are ASCII, hence never a
    continuation byte. Overlong forms, surrogates and values above U+10FFFF
    are rejected by narrowing the range of the first continuation byte.
*/
struct utf8_state {
    /** Continuation bytes still expected. */
    std::uint8_t need{};
    /** Smallest admissible next continuation byte. */
    std::uint8_t lo{0x80};
    /** Largest admissible next continuation byte. */
    std::uint8_t hi{0xBF};

    /** Start a sequence.
        @param b A byte at or above 0x80.
        @return False when b cannot start a well-formed sequence.
    */
    constexpr bool lead(unsigned char b) noexcept {
        lo = 0x80;
        hi = 0xBF;
        if (b >= 0xC2 && b <= 0xDF) {
            need = 1;
        } else if (b == 0xE0) {
            need = 2;
            lo = 0xA0;
        } else if (b == 0xED) {
            need = 2;
            hi = 0x9F;
        } else if (b >= 0xE1 && b <= 0xEF) {
            need = 2;
        } else if (b == 0xF0) {
            need = 3;
            lo = 0x90;
        } else if (b == 0xF4) {
            need = 3;
            hi = 0x8F;
        } else if (b >= 0xF1 && b <= 0xF3) {
            need = 3;
        } else {
            return false;
        }
        return true;
    }

    /** Continue a sequence.
        @param b Next byte.
        @return False when b is not an admissible continuation byte.
    */
    constexpr bool next(unsigned char b) noexcept {
        if (b < lo || b > hi) {
            return false;
        }
        lo = 0x80;
        hi = 0xBF;
        --need;
        return true;
    }
};

/** Byte classes of the recognizer, computed once per dialect. */
enum class byte_class : std::uint8_t {
    /** A byte that is field text by itself. */
    text,
    /** The delimiter. */
    delimiter,
    /** The quote character. */
    quote,
    /** CR. */
    cr,
    /** LF. */
    lf,
    /** A control character the dialect rejects. */
    control,
    /** A byte that starts a multibyte UTF-8 sequence. */
    lead,
    /** A byte that cannot start a UTF-8 sequence. */
    invalid,
};

/** Classify one byte under a dialect.
    @param b Byte value.
    @param d Validated dialect.
    @return Its class.
*/
constexpr byte_class classify(unsigned char b, dialect const& d) noexcept {
    if (b == static_cast<unsigned char>(d.delimiter)) {
        return byte_class::delimiter;
    }
    if (b == static_cast<unsigned char>(d.quote)) {
        return byte_class::quote;
    }
    if (b == '\r') {
        return byte_class::cr;
    }
    if (b == '\n') {
        return byte_class::lf;
    }
    if (d.text == text_validation::none) {
        return byte_class::text;
    }
    if (b < 0x20 || b == 0x7F) {
        return d.text == text_validation::utf8 ? byte_class::control : byte_class::text;
    }
    if (b < 0x80) {
        return byte_class::text;
    }
    return b >= 0xC2 && b <= 0xF4 ? byte_class::lead : byte_class::invalid;
}

/** The result of checking a complete value. */
struct text_check {
    /** success, invalid_utf8 or control_character. */
    errc code{};
    /** Offset of the first offending byte, or the size for a truncated sequence. */
    std::size_t at{};
};

/** Check a complete value as the encoder writes it.

    CR, LF and the delimiter are admissible text: the encoder quotes them,
    and every reader takes them as data inside quotes.
    @param value Bytes of the value.
    @param d Validated dialect.
    @param state Sequence state carried from a previous piece; updated.
    @return The first failure, or success.
*/
constexpr text_check check_text(std::string_view value, dialect const& d,
                                utf8_state& state) noexcept {
    if (d.text == text_validation::none) {
        return {};
    }
    for (std::size_t i = 0; i < value.size(); ++i) {
        auto const b = static_cast<unsigned char>(value[i]);
        if (state.need != 0u) {
            if (!state.next(b)) {
                return {.code = errc::invalid_utf8, .at = i};
            }
            continue;
        }
        switch (classify(b, d)) {
            case byte_class::lead: state.lead(b); break;
            case byte_class::invalid: return {.code = errc::invalid_utf8, .at = i};
            case byte_class::control: return {.code = errc::control_character, .at = i};
            default: break;
        }
    }
    return {};
}

}  // namespace webcpp::data_formats::csv::detail

#endif  // WEBCPP_DATA_FORMATS_CSV_DETAIL_TEXT_HPP
