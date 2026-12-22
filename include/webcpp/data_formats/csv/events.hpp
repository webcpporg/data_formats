// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_CSV_EVENTS_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <cstdint>
#include <string_view>

namespace webcpp::data_formats::csv {

/** The native events of a table, in the order the input holds them.

    A table is `table_begin`, then for each record `row_begin`, one field per
    field (zero or more `field_part` followed by one `field_end`) and
    `row_end`, then `table_end`. Every record has one field at least.
*/
enum class event_kind : std::uint8_t {
    /** The table starts, after a stripped byte order mark if any. */
    table_begin,
    /** A record starts. */
    row_begin,
    /** A nonempty piece of a field's unescaped value; more pieces follow. */
    field_part,
    /** A field is complete; `data` holds its last piece, possibly empty. */
    field_end,
    /** A record is complete, with its line break if any. */
    row_end,
    /** The input ended after the last record. */
    table_end,
};

/** The line break that ended a record. */
enum class terminator : std::uint8_t {
    /** The record ended at the end of input. */
    none,
    /** A lone LF ended the record (line_breaks::crlf_or_lf). */
    lf,
    /** CR LF ended the record. */
    crlf,
};

/** Length of a line break in bytes.
    @param t Line break.
    @return 0, 1 or 2.
*/
[[nodiscard]] constexpr std::uint64_t length(terminator t) noexcept {
    switch (t) {
        case terminator::crlf: return 2;
        case terminator::lf: return 1;
        case terminator::none: return 0;
    }
    return 0;
}

/** One native event, valid until the producer advances.

    Pieces are contiguous slices of the unescaped value. A doubled quote ends
    a piece: the next piece starts with the second quote of the pair, so
    `"c""d"` yields `c` then `"d`. The end of an input chunk also ends a
    piece. Concatenating the pieces of a field gives its value; the piece
    boundaries themselves carry no meaning.
*/
struct event {
    /** What the event denotes. */
    event_kind kind{};
    /** The line break of a row_end. */
    csv::terminator terminator{};
    /** For field events, whether the field is enclosed in quotes. */
    bool quoted{};
    /** For row and field events, whether the record is the header. */
    bool header{};
    /** For table_begin, whether a byte order mark was stripped. */
    bool bom{};
    /** A field piece, borrowed from the input or from the producer; never owned. */
    std::string_view data{};
    /** Absolute offset: of the table's first byte, the record's first byte, the piece's
        first byte, the field's opening quote or first byte, or the end of input. */
    std::uint64_t offset{};
    /** Exclusive absolute end: of the field's raw slice (after its closing quote) for
        field_end, of the record with its line break for row_end. */
    std::uint64_t end{};
    /** Zero-based record index of row and field events, the header included. */
    std::uint64_t row{};
    /** Zero-based field index of field events; the field count of row_end. */
    std::uint64_t field{};
    /** Total unescaped bytes of the field at field_end; the record count at table_end. */
    std::uint64_t size{};
    /** Doubled quotes in the field at field_end. */
    std::uint64_t escapes{};
};

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_EVENTS_HPP
