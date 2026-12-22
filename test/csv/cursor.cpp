// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull cursor: priming, next, skip, done, sticky failure, framing, field
// views and header names; and its Wire presentation, driven by wire::drive
// with a key-printing visitor and by a separate generic row visitor.

#include "harness.hpp"

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/system_error.hpp>

#include <cstddef>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {

using kinds = std::vector<csv::event_kind>;

kinds walk(csv::cursor& c) {
    kinds seen;
    error_code ec;
    while (!c.done()) {
        seen.push_back(c.current().kind);
        c.next(ec);
        BOOST_TEST(!ec);
    }
    return seen;
}

void priming_and_next() {
    using enum csv::event_kind;
    auto const in = "a,\"b,b\",\"c\"\"d\"\r\n"sv;
    error_code ec;
    csv::cursor c(in, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(!c.done());
    BOOST_TEST(c.current().kind == table_begin);
    BOOST_TEST((walk(c) == kinds{table_begin, row_begin, field_end, field_end, field_part,
                                 field_end, row_end, table_end}));
    BOOST_TEST(c.done());
    // Exhaustion is not an error, and stays so.
    c.next(ec);
    BOOST_TEST(!ec);
    BOOST_TEST(c.done());
    BOOST_TEST(!c.error());
}

void fields_and_offsets() {
    auto const in = "a,\"b,b\",\"c\"\"d\"\r\n"sv;
    error_code ec;
    csv::cursor c(in, ec);
    std::vector<std::string> raw;
    std::vector<std::string> value;
    while (!c.done()) {
        if (c.current().kind == csv::event_kind::field_end) {
            auto const f = c.field();
            raw.emplace_back(f.encoded_bytes());
            std::string v;
            f.append_to(v);
            value.push_back(v);
            BOOST_TEST_EQ(f.encoded_bytes().data(), in.data() + f.offset());
        }
        if (c.current().kind == csv::event_kind::row_end) {
            BOOST_TEST(c.current().terminator == csv::terminator::crlf);
            BOOST_TEST_EQ(c.current().offset, 0u);
            BOOST_TEST_EQ(c.current().end, 16u);
            BOOST_TEST_EQ(c.current().field, 3u);
        }
        c.next(ec);
    }
    BOOST_TEST((raw == std::vector<std::string>{"a", "\"b,b\"", "\"c\"\"d\""}));
    BOOST_TEST((value == std::vector<std::string>{"a", "b,b", "c\"d"}));
}

void skipping() {
    using enum csv::event_kind;
    auto const in = "a,\"x\"\"y\"\r\nb,c\r\nd,e"sv;
    error_code ec;
    {
        csv::cursor c(in, ec);
        c.skip(ec);  // the whole table
        BOOST_TEST(!ec);
        BOOST_TEST(c.done());
    }
    {
        csv::cursor c(in, ec);
        c.next(ec);  // row_begin of record 0
        c.skip(ec);  // record 0 with its row_end
        BOOST_TEST(!ec);
        BOOST_TEST(c.current().kind == row_begin);
        BOOST_TEST_EQ(c.current().row, 1u);
    }
    {
        csv::cursor c(in, ec);
        c.next(ec);
        c.next(ec);  // field a
        c.next(ec);  // field_part x
        BOOST_TEST(c.current().kind == field_part);
        c.skip(ec);  // through the field_end of x"y
        BOOST_TEST(c.current().kind == row_end);
        c.skip(ec);  // a plain event: next
        BOOST_TEST(c.current().kind == row_begin);
    }
}

void failures() {
    auto const in = "a,b\r\nc,\"d"sv;
    error_code ec;
    csv::cursor c(in, ec);
    BOOST_TEST(!ec);
    while (!ec && !c.done()) {
        c.next(ec);
    }
    BOOST_TEST(ec == csv::errc::unterminated_quote);
    BOOST_TEST(c.done());
    BOOST_TEST_EQ(c.location().offset, 7u);
    BOOST_TEST_EQ(c.location().row, 1u);
    BOOST_TEST_EQ(c.location().field, 1u);
    error_code again;
    c.next(again);
    BOOST_TEST(again == csv::errc::unterminated_quote);
    c.skip(again);
    BOOST_TEST(again == csv::errc::unterminated_quote);
    BOOST_TEST(c.error() == csv::errc::unterminated_quote);
    // A failure while priming.
    error_code primed;
    csv::cursor const bom("\357\273\277a"sv, primed);
    BOOST_TEST(primed == csv::errc::unexpected_bom);
    BOOST_TEST(bom.done());
    csv::parse_options bad;
    bad.dialect.delimiter = '"';
    csv::cursor const invalid("a"sv, primed, bad);
    BOOST_TEST(primed == csv::errc::invalid_dialect);
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    BOOST_TEST_THROWS(csv::cursor("\xEF\xBB\xBF"sv), boost::system::system_error);
    csv::cursor const fine("a"sv);
    BOOST_TEST(!fine.done());
#endif
}

void framing() {
    using enum csv::event_kind;
    auto const in = "a\r\nb,c"sv;
    csv::parse_options ragged;
    ragged.dialect.ragged = csv::ragged_rows::allow;
    error_code ec;
    csv::cursor c(in, ec, ragged, csv::framing::rows);
    BOOST_TEST(c.frame() == csv::framing::rows);
    BOOST_TEST((walk(c) ==
                kinds{row_begin, field_end, row_end, row_begin, field_end, field_end, row_end}));
    csv::cursor const empty(""sv, ec, csv::parse_options(), csv::framing::rows);
    BOOST_TEST(!ec);
    BOOST_TEST(empty.done());
    csv::cursor table(""sv, ec);
    BOOST_TEST((walk(table) == kinds{table_begin, table_end}));
}

void header_names() {
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    error_code ec;
    csv::cursor c("\"a\"\"b\",c\r\n1,2"sv, ec, o);
    BOOST_TEST(c.current().kind == csv::event_kind::table_begin);
    c.next(ec);
    BOOST_TEST(c.current().header);
    while (c.current().kind != csv::event_kind::row_end) {
        c.next(ec);
    }
    BOOST_TEST_EQ(c.header_size(), 2u);
    BOOST_TEST_EQ(c.header_name(0), "a\"b");
    BOOST_TEST_EQ(c.header_name(1), "c");
    c.next(ec);
    BOOST_TEST(!c.current().header);
}

void move_assignment() {
    // Cursors on different resources: the target releases its names and
    // takes the source's position and names with their resource, so nothing
    // is copied or allocated and a name taken from the source stays valid.
    test::counting_resource first;
    test::counting_resource second;
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    error_code ec;
    auto const to_data = [&](csv::cursor& c) {
        while (!c.done() && c.current().row == 0) {
            c.next(ec);
        }
    };
    csv::cursor target("p,q\r\n1,2\r\n"sv, ec, o, csv::framing::table, &first);
    to_data(target);
    BOOST_TEST(first.live > 0u);
    std::string_view name;
    {
        csv::cursor source("name,length\r\nx,\"y\"\"\"\r\n"sv, ec, o, csv::framing::table, &second);
        to_data(source);
        source.next(ec);  // the field x
        name = source.header_name(1);
        auto const allocations = second.allocations;
        auto const live = second.live;
        auto const matching = second.matching;
        target = std::move(source);
        BOOST_TEST_EQ(first.live, 0u);
        BOOST_TEST(second.is_bookkeeping(allocations, live, matching, 2));
    }
    BOOST_TEST_EQ(name, "length");
    BOOST_TEST(target.header_name(1).data() == name.data());
    BOOST_TEST(target.current().kind == csv::event_kind::field_end);
    BOOST_TEST_EQ(target.current().data, "x");
    target.next(ec);
    while (target.current().kind == csv::event_kind::field_part) {
        target.next(ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(target.field().encoded_bytes(), "\"y\"\"\"");
    BOOST_TEST_EQ(target.field().escapes(), 1u);
    target.next(ec);
    BOOST_TEST(target.current().kind == csv::event_kind::row_end);
    target.next(ec);
    BOOST_TEST(target.current().kind == csv::event_kind::table_end);
    target.next(ec);
    BOOST_TEST(target.done());
    BOOST_TEST(!ec);
}

void wide_header() {
    // 4,096 names within the default budgets: the names grow geometrically,
    // so they cost a logarithmic number of allocations and a small multiple
    // of their size, even in an arena that never frees.
    std::string in;
    for (int i = 0; i < 4096; ++i) {
        in += (i == 0 ? "" : ",") + std::string("c") + std::to_string(i);
    }
    in += "\r\n";
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    test::counting_resource names;
    error_code ec;
    csv::cursor c(in, ec, o, csv::framing::table, &names);
    while (!c.done()) {
        c.next(ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(c.header_size(), 4096u);
    BOOST_TEST_EQ(c.header_name(4095), "c4095");
    BOOST_TEST_LT(names.allocations, 64u);
    BOOST_TEST_LT(names.total, std::size_t{512} * 1024);
    std::vector<std::byte> buffer(std::size_t{1} << 20U);
    std::pmr::monotonic_buffer_resource arena(buffer.data(), buffer.size(),
                                              std::pmr::null_memory_resource());
    csv::cursor bounded(in, ec, o, csv::framing::table, &arena);
    while (!bounded.done()) {
        bounded.next(ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(bounded.header_size(), 4096u);
}

void no_header_allocates_nothing() {
    // The recognizer allocates only header names, and constructs their
    // storage with the first one: without a header nothing is allocated at
    // all, not even what a standard container allocates for itself (the MSVC
    // STL's checked iterators allocate a proxy, in noexcept constructors
    // where a refusal ends the program), so a resource that refuses every
    // allocation serves.
    auto const in = "a,\"b,b\",\"c\"\"d\"\r\n1,2,3"sv;
    test::counting_resource every;
    error_code ec;
    {
        csv::cursor c(in, ec, csv::parse_options(), csv::framing::table, &every);
        BOOST_TEST_EQ(walk(c).size(), 13u);
        csv::cursor const moved = std::move(c);
        BOOST_TEST(moved.done());
    }
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(every.allocations, 0u);
    csv::cursor refused(in, ec, csv::parse_options(), csv::framing::rows,
                        std::pmr::null_memory_resource());
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(walk(refused).size(), 11u);
    BOOST_TEST(!refused.error());
    BOOST_TEST_EQ(refused.header_size(), 0u);
}

/** The key-printing visitor of the shared conformance tests: prints positions,
    containers, keys and scalars. CSV has no keys: rows are sequences. */
struct printer {
    std::string out;

    wire::flow operator()(wire::event const& e, error_code& /*unused*/) {
        out += std::to_string(e.depth);
        switch (e.where) {
            case wire::position::root: out += 'r'; break;
            case wire::position::element: out += 'e'; break;
            case wire::position::key: out += 'k'; break;
            case wire::position::value: out += 'v'; break;
        }
        switch (e.kind) {
            case wire::event_kind::begin_array: out += '['; break;
            case wire::event_kind::end_array: out += ']'; break;
            case wire::event_kind::begin_map: out += '{'; break;
            case wire::event_kind::end_map: out += '}'; break;
            case wire::event_kind::text:
                out += e.where == wire::position::key ? "key:" : "";
                out += "'" + std::string(wire::as_text(e.data)) + "'";
                break;
            default: out += '?'; break;
        }
        out += ' ';
        return wire::flow::next;
    }
};

/** A generic algorithm over any Wire cursor whose root is a sequence of
    sequences of text: it visits rows, distinct from the key printer. */
template <wire::event_cursor C, class F>
void visit_rows(C& in, F&& row, error_code& ec) {
    std::vector<std::string> fields;
    std::size_t depth = 0;
    while (!ec && !in.done()) {
        auto const e = in.current();
        if (e.kind == wire::event_kind::begin_array) {
            ++depth;
            fields.clear();
        } else if (e.kind == wire::event_kind::end_array) {
            if (depth == 2 || (depth == 1 && e.where == wire::position::root && !fields.empty())) {
                row(fields);
            }
            fields.clear();
            --depth;
        } else if (e.kind == wire::event_kind::text) {
            fields.emplace_back(wire::as_text(e.data));
        } else {
            ec = wire::make_error_code(wire::errc::type_mismatch);
            return;
        }
        in.next(ec);
    }
}

void wire_presentation() {
    auto const in = "a,\"b,b\",\"c\"\"d\"\r\n1,2,3"sv;
    error_code ec;
    csv::wire_cursor w(in, ec);
    BOOST_TEST(!ec);
    printer p;
    BOOST_TEST(wire::drive(w, p, ec) == wire::drive_status::completed);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(p.out, "0r[ 1e[ 2e'a' 2e'b,b' 2e'c\"d' 1e] 1e[ 2e'1' 2e'2' 2e'3' 1e] 0r] ");
    BOOST_TEST(!p.out.contains('k'));

    csv::wire_cursor rows(in, ec, csv::parse_options(), csv::framing::rows);
    printer q;
    wire::drive(rows, q, ec);
    BOOST_TEST_EQ(q.out, "0r[ 1e'a' 1e'b,b' 1e'c\"d' 0r] 0r[ 1e'1' 1e'2' 1e'3' 0r] ");

    csv::wire_cursor again(in, ec);
    std::vector<std::vector<std::string>> seen;
    visit_rows(again, [&](std::vector<std::string> const& r) { seen.push_back(r); }, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(
        (seen == std::vector<std::vector<std::string>>{{"a", "b,b", "c\"d"}, {"1", "2", "3"}}));

    // flow::skip on a row consumes it through the native skip.
    csv::wire_cursor skipping(in, ec);
    std::size_t rows_seen = 0;
    std::string texts;
    auto skipper = [&](wire::event const& e, error_code&) {
        if (e.kind == wire::event_kind::begin_array && e.depth == 1 && rows_seen++ == 0) {
            return wire::flow::skip;
        }
        if (e.kind == wire::event_kind::text) {
            texts += wire::as_text(e.data);
        }
        return wire::flow::next;
    };
    BOOST_TEST(wire::drive(skipping, skipper, ec) == wire::drive_status::completed);
    BOOST_TEST_EQ(texts, "123");

    // A malformed table stops the pump with the native error.
    csv::wire_cursor broken("a\r\n\"b"sv, ec);
    printer r;
    BOOST_TEST(wire::drive(broken, r, ec) == wire::drive_status::failed);
    BOOST_TEST(ec == csv::errc::unterminated_quote);
    BOOST_TEST_EQ(broken.native().location().offset, 3u);
}

void move_wire_scratch() {
    test::counting_resource first;
    test::counting_resource second;
    error_code ec;
    csv::wire_cursor target("x"sv, ec, csv::parse_options(), csv::framing::rows, &first);
    auto const input = R"("a""b","a field too long for the short string ""buffer""")"sv;
    csv::wire_cursor source(input, ec, csv::parse_options(), csv::framing::rows, &second);
    source.next(ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(wire::as_text(source.current().data), "a\"b");
    csv::wire_cursor moved(std::move(source));
    BOOST_TEST_EQ(wire::as_text(moved.current().data), "a\"b");
    target = std::move(moved);
    BOOST_TEST_EQ(wire::as_text(target.current().data), "a\"b");
    auto const before = second.allocations;
    target.next(ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(wire::as_text(target.current().data),
                  "a field too long for the short string \"buffer\"");
    BOOST_TEST_EQ(second.allocations, before);
    BOOST_TEST(first.live > 0u);
}

void wire_scratch_on_demand() {
    // The Wire cursor constructs its scratch with the first value with
    // doubled quotes: before one, nothing is allocated for it.
    test::counting_resource every;
    error_code ec;
    {
        csv::wire_cursor w("a,\"b,b\"\r\n1,2"sv, ec, csv::parse_options(), csv::framing::table,
                           &every);
        printer p;
        BOOST_TEST(wire::drive(w, p, ec) == wire::drive_status::completed);
        BOOST_TEST_EQ(p.out, "0r[ 1e[ 2e'a' 2e'b,b' 1e] 1e[ 2e'1' 2e'2' 1e] 0r] ");
    }
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(every.allocations, 0u);
    csv::wire_cursor refused("a,b\r\n1,2"sv, ec, csv::parse_options(), csv::framing::rows,
                             std::pmr::null_memory_resource());
    printer r;
    BOOST_TEST(wire::drive(refused, r, ec) == wire::drive_status::completed);
    BOOST_TEST_EQ(r.out, "0r[ 1e'a' 1e'b' 0r] 0r[ 1e'1' 1e'2' 0r] ");
    // A value with doubled quotes is unescaped into the scratch, from the
    // resource; one too long for any short string buffer allocates.
    csv::wire_cursor escaped(R"("a value too long for a short string ""buffer""")"sv, ec,
                             csv::parse_options(), csv::framing::rows, &every);
    printer q;
    BOOST_TEST(wire::drive(escaped, q, ec) == wire::drive_status::completed);
    BOOST_TEST_EQ(q.out, "0r[ 1e'a value too long for a short string \"buffer\"' 0r] ");
    BOOST_TEST(every.allocations > 0u);
}

}  // namespace

int main() {
    priming_and_next();
    fields_and_offsets();
    skipping();
    failures();
    framing();
    header_names();
    move_assignment();
    wide_header();
    no_header_allocates_nothing();
    wire_presentation();
    move_wire_scratch();
    wire_scratch_on_demand();
    return boost::report_errors();
}
