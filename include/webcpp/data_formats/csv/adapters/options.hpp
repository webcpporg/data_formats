// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ADAPTERS_OPTIONS_HPP
#define WEBCPP_DATA_FORMATS_CSV_ADAPTERS_OPTIONS_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/detail/number.hpp>
#include <webcpp/data_formats/csv/options.hpp>

#include <webcpp/wire/project.hpp>

namespace webcpp::data_formats::csv {

/** The dialect of the typed operations: RFC 4180 whose first record names the columns.

    Every other choice keeps the strict default of `dialect`. A positional
    mapping without a header is selected explicitly with header_row::absent.
*/
inline constexpr dialect table_dialect{.header = header_row::present};

/** Options of the typed readers: parser_for, project and the Codecs decoder.

    With a header (the default) each data record maps to a described
    record by column name; without one, field i maps to the i-th member in
    declaration order.
*/
struct read_options {
    /** Dialect and budgets of the input; the header is present by default. */
    csv::parse_options parsing{.dialect = table_dialect};
    /** Columns no member describes: unknown_field, or skipped with unknown_keys::ignore.

        A missing column is always missing_field. */
    wire::unknown_keys unknown_columns = wire::unknown_keys::reject;
    /** The texts of bool members; without them a bool member is unsupported_value. */
    bool_text booleans{};
};

/** Options of the typed writers: the serializer and the Codecs encoder.

    With a header (the default) the first record holds the resolved member
    names in declaration order; without one, only the values are written.
*/
struct write_options {
    /** Dialect, budgets and writing style; the header is present by default. */
    csv::encode_options encoding{.dialect = table_dialect};
    /** The texts of bool members; without them a bool member is unsupported_value. */
    bool_text booleans{};
};

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_ADAPTERS_OPTIONS_HPP
