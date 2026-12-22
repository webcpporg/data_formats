// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_OPTIONS_HPP
#define WEBCPP_DATA_FORMATS_CSV_OPTIONS_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>

#include <cstdint>

namespace webcpp::data_formats::csv {

/** Which line breaks end a record outside quotes, with quoted CR and LF always treated as data. */
enum class line_breaks : std::uint8_t {
    /** Only CR LF, with a lone CR or LF rejected as required by RFC 4180. */
    crlf,
    /** CR LF or a lone LF, with a lone CR rejected. */
    crlf_or_lf,
};

/** Whether the last record needs a line break. */
enum class final_break : std::uint8_t {
    /** The last record may end at the end of input (RFC 4180 rule 2). */
    optional,
    /** Every record, the last included, ends with a line break. */
    required,
};

/** Whether the first record names the columns: the `header` parameter of text/csv. */
enum class header_row : std::uint8_t {
    /** Every record is data (`header=absent`). */
    absent,
    /** The first record is the header (`header=present`); an empty input is missing_header. */
    present,
};

/** What a UTF-8 byte order mark at offset zero means, with U+FEFF elsewhere treated as ordinary
 * text. */
enum class bom_policy : std::uint8_t {
    /** The mark is an unexpected_bom error. */
    reject,
    /** The mark is text: the first field starts with U+FEFF. */
    accept,
    /** The mark is removed before the first record and reported on table_begin. */
    strip,
};

/** What a line holding only a line break outside quotes means. */
enum class blank_lines : std::uint8_t {
    /** A record with one empty field, as the RFC 4180 grammar reads it. */
    record,
    /** Nothing: the line is skipped and no record is produced. */
    skip,
};

/** What an input without any data byte holds. */
enum class empty_input : std::uint8_t {
    /** Zero records. */
    no_records,
    /** One record with one empty field, as the RFC 4180 grammar reads it. */
    one_empty_field,
};

/** What a delimiter right before a line break or the end of input means. */
enum class terminal_empty : std::uint8_t {
    /** It ends a last, empty field: `a,` is two fields (RFC 4180 grammar). */
    field,
    /** It is a trailing_delimiter error (RFC 4180 prose, rule 4); `a,""` stays valid. */
    reject,
};

/** Whether records may differ in field count. */
enum class ragged_rows : std::uint8_t {
    /** Every record has the field count of the first one; otherwise field_count_mismatch. */
    reject,
    /** Records may have any number of fields. */
    allow,
};

/** Whether header names must be unique; applies only with header_row::present. */
enum class duplicate_headers : std::uint8_t {
    /** Two equal names (compared as exact bytes) are a duplicate_header error. */
    reject,
    /** Names may repeat; a mapping by name still refuses them. */
    allow,
};

/** How the bytes of a field are checked under the ASCII syntax rules. */
enum class text_validation : std::uint8_t {
    /** Strict UTF-8 (no overlong form, surrogate or value above U+10FFFF); the C0 controls
        and DEL are errors except CR and LF inside quotes. */
    utf8,
    /** Strict UTF-8; every control character is text, CR and LF still need quotes. */
    utf8_controls,
    /** Fields are opaque octets: no encoding or control check. */
    none,
};

/** Every reading and writing choice that RFC 4180 leaves open, explicit and strict by default.

    The defaults read exactly the RFC 4180 grammar with UTF-8 text, refuse
    every ambiguity, and never become looser. A dialect is validated by
    `validate`: the delimiter is TAB or ASCII punctuation, the quote is ASCII
    punctuation other than `+`, `-` and `.`, and they differ.
*/
struct dialect {
    /** Field separator: TAB or one ASCII punctuation character. */
    char delimiter = ',';
    /** Quote character: one ASCII punctuation character other than `+`, `-` and `.`, which
        number texts use; doubled inside quotes. */
    char quote = '"';
    /** Record terminators accepted by readers. */
    line_breaks breaks = line_breaks::crlf;
    /** Whether readers need a line break after the last record. */
    final_break last = final_break::optional;
    /** Whether the first record is a header. */
    header_row header = header_row::absent;
    /** Treatment of a byte order mark. */
    bom_policy bom = bom_policy::reject;
    /** Treatment of blank lines. */
    blank_lines blanks = blank_lines::record;
    /** Meaning of an input without data bytes. */
    empty_input empty = empty_input::no_records;
    /** Treatment of a delimiter before a line break or the end. */
    terminal_empty terminal = terminal_empty::field;
    /** Treatment of records whose field count differs from the first one. */
    ragged_rows ragged = ragged_rows::reject;
    /** Treatment of repeated header names. */
    duplicate_headers duplicates = duplicate_headers::reject;
    /** Validation of field bytes. */
    text_validation text = text_validation::utf8;
};

namespace detail {

/** ASCII punctuation: the bytes 0x21 to 0x2F, 0x3A to 0x40, 0x5B to 0x60 and 0x7B to 0x7E. */
constexpr bool punctuation(char c) noexcept {
    auto const b = static_cast<unsigned char>(c);
    return (b >= 0x21 && b <= 0x2F) || (b >= 0x3A && b <= 0x40) || (b >= 0x5B && b <= 0x60) ||
           (b >= 0x7B && b <= 0x7E);
}

/** Whether a character can quote fields: ASCII punctuation that no number text holds.

    Integers and floats are written with digits, letters, `+`, `-` and `.`
    only, so a number never holds the quote and is never escaped: every
    typed reader converts it from one contiguous slice.
    @param c Candidate quote.
    @return True when c may be the quote of a dialect.
*/
constexpr bool quote_character(char c) noexcept {
    return punctuation(c) && c != '+' && c != '-' && c != '.';
}

}  // namespace detail

/** Check that a dialect is consistent.
    @param d Dialect to check.
    @return invalid_dialect for a delimiter or quote outside their sets or equal to each
    other, otherwise success.
*/
[[nodiscard]] constexpr errc validate(dialect const& d) noexcept {
    bool const delimiter_ok = d.delimiter == '\t' || detail::punctuation(d.delimiter);
    if (!delimiter_ok || !detail::quote_character(d.quote) || d.delimiter == d.quote) {
        return errc::invalid_dialect;
    }
    return errc::success;
}

/** Budgets of one table, the same for every reader and for the encoder.

    Every count is a std::uint64_t on every target. Raw sizes count the input
    bytes including quotes, so they also bound the unescaped values.
*/
struct limits {
    /** Maximum input bytes of a table, byte order mark and blank lines included;
        for the encoder, the maximum output bytes. */
    std::uint64_t max_input_bytes = std::uint64_t{64} * 1024 * 1024;
    /** Maximum raw bytes of a record, its line break included. */
    std::uint64_t max_record_bytes = std::uint64_t{16} * 1024 * 1024;
    /** Maximum raw bytes of a field, its quotes included. */
    std::uint64_t max_field_bytes = std::uint64_t{16} * 1024 * 1024;
    /** Maximum fields in one record. */
    std::uint64_t max_fields = 4096;
    /** Maximum records in a table, the header included. */
    std::uint64_t max_records = std::uint64_t{4} * 1024 * 1024;
    /** Maximum unescaped bytes of all header names together, kept while reading. */
    std::uint64_t max_header_bytes = std::uint64_t{64} * 1024;
};

/** Options of every reader: the parser, the cursor and the views. */
struct parse_options {
    /** The dialect of the input. */
    csv::dialect dialect{};
    /** Budgets of the input. */
    csv::limits limits{};
};

/** The line break the encoder writes after every record. */
enum class line_break : std::uint8_t {
    /** CR LF, readable by every dialect. */
    crlf,
    /** LF, readable only with line_breaks::crlf_or_lf. */
    lf,
};

/** When the encoder quotes a field that does not need quotes. */
enum class quoting : std::uint8_t {
    /** Only when needed: delimiter, quote, CR or LF in the value, a record of one empty
        field, a leading U+FEFF in the first field, a rejected terminal empty field. */
    minimal,
    /** Every field. */
    all,
};

/** Options of the encoder. */
struct encode_options {
    /** The dialect the output is read with; the encoder writes only what it accepts. */
    csv::dialect dialect{};
    /** Budgets the output stays within, so that a reader with the same limits accepts it. */
    csv::limits limits{};
    /** Line break written after every record, the last one included. */
    line_break terminator = line_break::crlf;
    /** Quoting style. */
    csv::quoting quoting = csv::quoting::minimal;
    /** Also quote a value with a leading or trailing space or TAB.

        By default the encoder writes the spaces as given and every reader keeps them. */
    bool quote_padded = false;
};

/** Check that encoder options are consistent with their dialect.
    @param o Options to check.
    @return invalid_dialect when the dialect is invalid or the line break is one the
    dialect does not read, otherwise success.
*/
[[nodiscard]] constexpr errc validate(encode_options const& o) noexcept {
    if (auto const e = validate(o.dialect); e != errc::success) {
        return e;
    }
    if (o.terminator == line_break::lf && o.dialect.breaks != line_breaks::crlf_or_lf) {
        return errc::invalid_dialect;
    }
    return errc::success;
}

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_OPTIONS_HPP
