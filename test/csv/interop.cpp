// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The text/csv registration: the media type parameters that select a dialect
// (charset, header), and RFC 7111 fragment identifiers (row, col, cell) over
// the two fixtures of the specification checklist and a small weather table.

#include <webcpp/data_formats/csv.hpp>

#include <boost/core/lightweight_test.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
using namespace std::string_view_literals;

namespace {

void media_types() {
    auto present = csv::dialect_of_media_type("text/csv; charset=utf-8; header=present");
    BOOST_TEST(present && present->header == csv::header_row::present);
    auto absent = csv::dialect_of_media_type("TEXT/CSV;header=absent;charset=\"US-ASCII\"");
    BOOST_TEST(absent && absent->header == csv::header_row::absent);
    // Without a header parameter the base dialect decides.
    auto keep = csv::dialect_of_media_type("text/csv", csv::table_dialect);
    BOOST_TEST(keep && keep->header == csv::header_row::present);
    auto empty = csv::dialect_of_media_type("text/csv; ; header=present ;");
    BOOST_TEST(empty && empty->header == csv::header_row::present);
    // Other dialect choices are kept.
    csv::dialect const tsv{.delimiter = '\t'};
    auto t = csv::dialect_of_media_type("text/csv;header=present", tsv);
    BOOST_TEST(t && t->delimiter == '\t');
    auto const refuse = [](std::string_view m, csv::errc want) {
        auto const r = csv::dialect_of_media_type(m);
        BOOST_TEST(!r && r.error() == want);
    };
    refuse("text/plain", csv::errc::invalid_media_type);
    refuse("text/csv; header=Present", csv::errc::invalid_media_type);
    refuse("text/csv; header=present; header=absent", csv::errc::invalid_media_type);
    refuse("text/csv; delimiter=;", csv::errc::invalid_media_type);
    refuse("text/csv; header", csv::errc::invalid_media_type);
    refuse("text/csv; header=present extra", csv::errc::invalid_media_type);
    refuse("text/csv; charset=\"utf-8", csv::errc::invalid_media_type);
    refuse("text/csv; charset=iso-8859-1", csv::errc::unsupported_charset);
    refuse("text/csv; charset=utf-16", csv::errc::unsupported_charset);
    BOOST_TEST_EQ(csv::media_type_of(csv::table_dialect),
                  "text/csv; charset=utf-8; header=present");
    BOOST_TEST_EQ(csv::media_type_of(csv::dialect{}), "text/csv; charset=utf-8; header=absent");
}

/** The fields a fragment selects in a table, as "row,col" pairs from one. */
std::string selected(std::string_view table, std::string_view fragment) {
    auto f = csv::fragment::parse(fragment);
    if (!f) {
        return "invalid";
    }
    csv::parse_options o;
    o.dialect.ragged = csv::ragged_rows::allow;
    auto doc = csv::parse_view(table, o);
    if (!doc) {
        return "unreadable";
    }
    std::string out;
    auto const rows = doc->records();
    for (std::size_t r = 0; r < rows.size(); ++r) {
        auto const row = rows[r];
        for (std::size_t c = 0; c < row.size(); ++c) {
            if (f->selects(r + 1, c + 1, rows.size(), row.size())) {
                std::string v;
                row[c].append_to(v);
                out += v + ";";
            }
        }
    }
    return out;
}

void fragments() {
    // The record fixture: the header is row 1.
    constexpr auto f2 = "name,length\r\ndemo,42\r\n"sv;
    BOOST_TEST_EQ(selected(f2, "row=1"), "name;length;");
    BOOST_TEST_EQ(selected(f2, "row=2"), "demo;42;");
    BOOST_TEST_EQ(selected(f2, "row=*"), "demo;42;");
    BOOST_TEST_EQ(selected(f2, "col=2"), "length;42;");
    BOOST_TEST_EQ(selected(f2, "cell=2,2"), "42;");
    BOOST_TEST_EQ(selected(f2, "row=3"), "");
    BOOST_TEST_EQ(selected(f2, "row=2-5"), "demo;42;");
    BOOST_TEST_EQ(selected(f2, "row=2-1"), "");
    BOOST_TEST_EQ(selected(f2, "cell=1,1-2,2"), "name;length;demo;42;");
    // The quoted fixture: cells are unescaped values.
    constexpr auto f1 = "a,\"b,b\",\"c\"\"d\"\r\n"sv;
    BOOST_TEST_EQ(selected(f1, "col=2"), "b,b;");
    BOOST_TEST_EQ(selected(f1, "cell=1,3"), "c\"d;");
    BOOST_TEST_EQ(selected(f1, "col=4"), "");
    BOOST_TEST_EQ(selected(f1, "col=2-9"), "b,b;c\"d;");
    BOOST_TEST_EQ(selected(f1, "cell=1,1-1,*"), "a;b,b;c\"d;");
    // A small table: disjoint and overlapping unions, ignored specs, saturation.
    constexpr auto weather = "day,temp\r\n1,10\r\n2,11\r\n3,12\r\n4,13\r\n5,14\r\n"sv;
    BOOST_TEST_EQ(selected(weather, "row=3;6"), "2;11;5;14;");
    BOOST_TEST_EQ(selected(weather, "row=3-5;4-5"), "2;11;3;12;4;13;");
    BOOST_TEST_EQ(selected(weather, "row=1-2;5-4;6"), "day;temp;1;10;5;14;");
    BOOST_TEST_EQ(selected(weather, "row=5-*"), "4;13;5;14;");
    BOOST_TEST_EQ(selected(weather, "row=*-3"), "");
    BOOST_TEST_EQ(selected(weather, "row=0"), "");
    BOOST_TEST_EQ(selected(weather, "row=0-2"), "");
    BOOST_TEST_EQ(selected(weather, "row=007"), "");
    BOOST_TEST_EQ(selected(weather, "row=006"), "5;14;");
    BOOST_TEST_EQ(selected(weather, "row=99999999999999999999999"), "");
    BOOST_TEST_EQ(selected(weather, "cell=4,1-6,2"), "3;12;4;13;5;14;");
    BOOST_TEST_EQ(selected(weather, "cell=*,*"), "14;");
    // Syntax errors: the whole fragment is invalid and must be ignored.
    for (auto const* const bad : {
             "",
             "row",
             "row=",
             "row=1;",
             "row=a",
             "Row=1",
             "row=1-",
             "row=1,2",
             "col=1;row=2",
             "cell=1",
             "cell=1,",
             "cell=1,1-2",
             "cell=1,1-2,",
             "row=-1",
             "row=1 ",
         }) {
        auto const f = csv::fragment::parse(bad);
        BOOST_TEST(!f && f.error() == csv::errc::invalid_fragment);
    }
    auto f = csv::fragment::parse("cell=2,1-*,3;1,1");
    if (BOOST_TEST(f.has_value())) {
        BOOST_TEST(f->which() == csv::fragment::selector::cell);
        BOOST_TEST_EQ(f->specs().size(), 2U);
        BOOST_TEST(f->specs()[0].last_row.last);
        BOOST_TEST_EQ(f->specs()[0].last_col.number, 3U);
    }
}

}  // namespace

int main() {
    media_types();
    fragments();
    return boost::report_errors();
}
