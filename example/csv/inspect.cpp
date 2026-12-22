// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv.hpp>

#include <webcpp/wire/cursor.hpp>

#include <iostream>
#include <string>
#include <string_view>

namespace csv = webcpp::data_formats::csv;
namespace wire = webcpp::wire;

namespace {

// The generic view: a table is a sequence of rows of text, never of keys.
struct event_printer {
    std::size_t texts = 0;

    wire::flow operator()(wire::event const& e, boost::system::error_code& /*ec*/) {
        if (e.kind == wire::event_kind::begin_array) {
            std::cout << (e.depth == 0 ? "table[" : " row[");
        } else if (e.kind == wire::event_kind::end_array) {
            std::cout << (e.depth == 0 ? " ]\n" : "]");
        } else {
            std::cout << (texts++ % 2 == 0 ? "" : ",") << wire::as_text(e.data);
        }
        return wire::flow::next;
    }
};

}  // namespace

int main() {
    std::string const input = "day,temp\r\nmon,10\r\ntue,\"11\"\r\nwed,12\r\n";

    // The media type says whether the first record is a header.
    auto const dialect = csv::dialect_of_media_type("text/csv; charset=utf-8; header=present");
    if (!dialect) {
        return 1;
    }
    csv::parse_options const options{.dialect = *dialect};

    // An index: columns by header name, rows by position.
    auto doc = csv::parse_view(input, options);
    if (!doc) {
        return 1;
    }
    auto const temp = doc->column("temp").value_or(0);
    std::string_view separator;
    for (auto const row : doc->rows()) {
        auto const t = row[temp].try_to_integer<int>();
        std::cout << separator << row[0].encoded_bytes() << '=' << (t ? *t : -1);
        separator = " ";
    }
    std::cout << '\n';

    // RFC 7111 counts records from one, the header included.
    auto const cells = csv::fragment::parse("cell=2,1-3,2");
    auto const records = doc->records();
    separator = {};
    for (std::size_t r = 0; cells && r < records.size(); ++r) {
        for (std::size_t c = 0; c < records[r].size(); ++c) {
            if (cells->selects(r + 1, c + 1, records.size(), records[r].size())) {
                std::cout << separator << records[r][c].encoded_bytes();
                separator = " ";
            }
        }
    }
    std::cout << '\n';

    // Any Wire algorithm reads the same table through a cursor of generic events.
    boost::system::error_code ec;
    csv::wire_cursor cursor(input, ec, options);
    event_printer visitor;
    wire::drive(cursor, visitor, ec);
    return ec ? 1 : 0;
}

// end::program[]
