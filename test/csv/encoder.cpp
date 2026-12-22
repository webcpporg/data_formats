// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The validating encoder: every operation, the minimal quoting rules, exact
// bytes of F1 and F2, dialects, misuse refused without writing, first-error
// retention, reset, budgets, sinks (span, count, borrowing) and fields in
// pieces; every accepted output reads back to the same table.

#include "harness.hpp"

#include <webcpp/wire/sink.hpp>

#include <array>
#include <cstddef>
#include <memory_resource>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;
using test::table;

namespace {

csv::parse_options reader(csv::encode_options const& o) {
    return {.dialect = o.dialect, .limits = o.limits};
}

/** Encode, require success and exact bytes, and read the bytes back. */
void writes(table const& t, std::string_view want, csv::encode_options const& o = {}) {
    error_code ec;
    auto const out = test::encode(t, o, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(out, want);
    auto const back = test::read_all(out, reader(o));
    BOOST_TEST(!back.ec);
    BOOST_TEST(test::values(back) == t);
}

void refuses(table const& t, csv::errc code, csv::encode_options const& o = {}) {
    error_code ec;
    test::encode(t, o, ec);
    BOOST_TEST_EQ(ec, csv::make_error_code(code));
}

void fixtures() {
    writes({{"a", "b,b", "c\"d"}}, "a,\"b,b\",\"c\"\"d\"\r\n");
    csv::encode_options h;
    h.dialect.header = csv::header_row::present;
    writes({{"name", "length"}, {"demo", "42"}}, "name,length\r\ndemo,42\r\n", h);
    writes({}, "");
    writes({{"aaa", "b\r\nbb", "ccc"}, {"zzz", "yyy", "xxx"}},
           "aaa,\"b\r\nbb\",ccc\r\nzzz,yyy,xxx\r\n");
}

void quoting() {
    writes({{"a\nb"}}, "\"a\nb\"\r\n");
    writes({{"a\rb"}}, "\"a\rb\"\r\n");
    writes({{"\""}}, "\"\"\"\"\r\n");
    writes({{"x\"\"y"}}, "\"x\"\"\"\"y\"\r\n");
    // A record of one empty field is quoted so that it is not a blank line.
    writes({{""}}, "\"\"\r\n");
    writes({{""}, {""}}, "\"\"\r\n\"\"\r\n");
    // Other empty fields are written as nothing.
    writes({{"", "", ""}}, ",,\r\n");
    writes({{"a", ""}}, "a,\r\n");
    // Spaces and formulas are kept as they are, unquoted.
    writes({{" a ", "=1+1", "@x", "-2", "+3"}}, " a ,=1+1,@x,-2,+3\r\n");
    // A leading U+FEFF in the first field is quoted, so no reader takes it for a mark.
    writes({{"\357\273\277a", "\xEF\xBB\xBF"}, {"\xEF\xBB\xBF", "b"}},
           "\"\357\273\277a\",\xEF\xBB\xBF\r\n\xEF\xBB\xBF,b\r\n");
    csv::encode_options keep;
    keep.dialect.bom = csv::bom_policy::strip;
    writes({{"\xEF\xBB\xBF"}}, "\"\xEF\xBB\xBF\"\r\n", keep);
    // Padded values on request.
    csv::encode_options padded;
    padded.quote_padded = true;
    writes({{" a", "b\t", "c d", ""}}, "\" a\",\"b\t\",c d,\r\n", [&] {
        auto o = padded;
        o.dialect.text = csv::text_validation::utf8_controls;
        return o;
    }());
    // Every field quoted on request.
    csv::encode_options all;
    all.quoting = csv::quoting::all;
    writes({{"a", "", "c\"d"}}, "\"a\",\"\",\"c\"\"d\"\r\n", all);
    // A rejected terminal empty field is quoted.
    csv::encode_options terminal;
    terminal.dialect.terminal = csv::terminal_empty::reject;
    writes({{"a", ""}, {"", "b"}}, "a,\"\"\r\n,b\r\n", terminal);
}

void dialects() {
    csv::encode_options lf;
    lf.dialect.breaks = csv::line_breaks::crlf_or_lf;
    lf.terminator = csv::line_break::lf;
    writes({{"a", "b"}, {"c\nd", "e"}}, "a,b\n\"c\nd\",e\n", lf);
    csv::encode_options bad_lf;
    bad_lf.terminator = csv::line_break::lf;
    refuses({{"a"}}, csv::errc::invalid_dialect, bad_lf);
    csv::encode_options semicolon;
    semicolon.dialect.delimiter = ';';
    writes({{"a,b", "c;d"}}, "a,b;\"c;d\"\r\n", semicolon);
    csv::encode_options tab;
    tab.dialect.delimiter = '\t';
    writes({{"a b", "c\td"}}, "a b\t\"c\td\"\r\n", tab);
    csv::encode_options single;
    single.dialect.quote = '\'';
    writes({{"it's", "\"q\""}}, "'it''s',\"q\"\r\n", single);
    csv::encode_options invalid;
    invalid.dialect.delimiter = 'x';
    refuses({{"a"}}, csv::errc::invalid_dialect, invalid);
    csv::encode_options ragged;
    ragged.dialect.ragged = csv::ragged_rows::allow;
    writes({{"a", "b"}, {"c"}, {"d", "e", "f"}}, "a,b\r\nc\r\nd,e,f\r\n", ragged);
    csv::encode_options dup;
    dup.dialect.header = csv::header_row::present;
    dup.dialect.duplicates = csv::duplicate_headers::allow;
    writes({{"x", "x"}, {"1", "2"}}, "x,x\r\n1,2\r\n", dup);
    csv::encode_options none;
    none.dialect.text = csv::text_validation::none;
    writes({{"\xFF", std::string("\0\x01", 2)}}, "\xFF,\0\x01\r\n"sv, none);
}

void misuse() {
    std::string out;
    csv::string_sink sink(out);
    csv::encoder e(sink);
    BOOST_TEST(e.field("a").error() == csv::errc::invalid_state);
    // The failure is sticky: every later call reports it and writes nothing.
    BOOST_TEST(e.begin_table().error() == csv::errc::invalid_state);
    BOOST_TEST(e.error() == csv::errc::invalid_state);
    BOOST_TEST(out.empty());
    e.reset();
    BOOST_TEST(!e.error());
    BOOST_TEST(e.begin_row().error() == csv::errc::invalid_state);
    e.reset();
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.end_row().error() == csv::errc::invalid_state);
    e.reset();
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.begin_table().error() == csv::errc::invalid_state);
    e.reset();
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.begin_row());
    BOOST_TEST(e.begin_row().error() == csv::errc::invalid_state);
    e.reset();
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.begin_row());
    BOOST_TEST(e.end_row().error() == csv::errc::empty_row);
    e.reset();
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.begin_row());
    BOOST_TEST(e.end_table().error() == csv::errc::invalid_state);
    // A second table after completion.
    e.reset();
    out.clear();
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.row({"a"}));
    BOOST_TEST(e.end_table());
    BOOST_TEST(e.done());
    BOOST_TEST(e.begin_table().error() == csv::errc::invalid_state);
    BOOST_TEST(!e.done() || e.error());
    BOOST_TEST_EQ(out, "a\r\n");
    // Ragged records, both ways, refused at the offending call.
    refuses({{"a", "b"}, {"c"}}, csv::errc::field_count_mismatch);
    refuses({{"a"}, {"b", "c"}}, csv::errc::field_count_mismatch);
    {
        out.clear();
        csv::encoder r(sink);
        BOOST_TEST(r.begin_table());
        BOOST_TEST(r.row({"a"}));
        BOOST_TEST(r.begin_row());
        BOOST_TEST(r.field("b"));
        BOOST_TEST(r.field("c").error() == csv::errc::field_count_mismatch);
        // Nothing of the refused field was written.
        BOOST_TEST_EQ(out, "a\r\nb");
        BOOST_TEST_EQ(r.bytes_written(), out.size());
    }
    // Header rules.
    csv::encode_options h;
    h.dialect.header = csv::header_row::present;
    refuses({{"x", "y", "x"}, {"1", "2", "3"}}, csv::errc::duplicate_header, h);
    refuses({}, csv::errc::missing_header, h);
    writes({{"x", "y"}}, "x,y\r\n", h);
    csv::encode_options one;
    one.dialect.empty = csv::empty_input::one_empty_field;
    refuses({}, csv::errc::empty_table, one);
    writes({{""}}, "\"\"\r\n", one);
    // Text the dialect does not read.
    refuses({{"\xC3"}}, csv::errc::invalid_utf8);
    refuses({{"\xC3\x28"}}, csv::errc::invalid_utf8);
    refuses({{"\xED\xA0\x80"}}, csv::errc::invalid_utf8);
    refuses({{"a\tb"}}, csv::errc::control_character);
    refuses({{std::string("a\0b", 3)}}, csv::errc::control_character);
    refuses({{"\x7F"}}, csv::errc::control_character);
    csv::encode_options controls;
    controls.dialect.text = csv::text_validation::utf8_controls;
    writes({{"a\tb", std::string("\0", 1)}}, "a\tb,\0\r\n"sv, controls);
}

void budgets() {
    auto const with = [](auto f) {
        csv::encode_options o;
        f(o.limits);
        return o;
    };
    auto const field3 = with([](csv::limits& l) { l.max_field_bytes = 3; });
    writes({{"abc", "\"\""}}, "abc,\"\"\"\"\"\"\r\n", [] {
        csv::encode_options o;
        o.limits.max_field_bytes = 6;
        return o;
    }());
    refuses({{"abcd"}}, csv::errc::field_limit_exceeded, field3);
    refuses({{"a,b"}}, csv::errc::field_limit_exceeded, field3);
    writes({{"a"}}, "a\r\n", field3);
    writes({{"a", ""}}, "a,\r\n", field3);
    auto const field1 = with([](csv::limits& l) { l.max_field_bytes = 1; });
    refuses({{""}}, csv::errc::field_limit_exceeded, field1);
    auto const record5 = with([](csv::limits& l) { l.max_record_bytes = 5; });
    writes({{"a", "b"}, {"cd", ""}}, "a,b\r\ncd,\r\n", record5);
    refuses({{"ab", "c"}}, csv::errc::record_limit_exceeded, record5);
    refuses({{"abcdef"}}, csv::errc::record_limit_exceeded, record5);
    auto const fields2 = with([](csv::limits& l) { l.max_fields = 2; });
    refuses({{"a", "b", "c"}}, csv::errc::too_many_fields, fields2);
    auto const records1 = with([](csv::limits& l) { l.max_records = 1; });
    refuses({{"a"}, {"b"}}, csv::errc::too_many_records, records1);
    auto const output6 = with([](csv::limits& l) { l.max_input_bytes = 6; });
    writes({{"a"}, {"b"}}, "a\r\nb\r\n", output6);
    refuses({{"a"}, {"bc"}}, csv::errc::output_limit_exceeded, output6);
    auto names = with([](csv::limits& l) { l.max_header_bytes = 3; });
    names.dialect.header = csv::header_row::present;
    writes({{"ab", "c"}}, "ab,c\r\n", names);
    refuses({{"ab", "cd"}}, csv::errc::header_limit_exceeded, names);
}

/** A borrowing sink that records which spans it borrowed. */
struct borrowing {
    std::string out;
    std::vector<char const*> lent;

    void write(wire::byte_view b, error_code& /*unused*/) { out.append(wire::as_text(b)); }

    void write_borrowed(wire::byte_view b, error_code& /*unused*/) {
        lent.push_back(reinterpret_cast<char const*>(b.data()));
        out.append(wire::as_text(b));
    }
};

void sinks() {
    // A span that is too small: the sink's error is kept.
    std::array<std::byte, 8> storage{};
    csv::span_sink span(storage);
    csv::encoder e(span);
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.row({"abc", "de"}));
    auto const r = e.row({"fgh"});
    BOOST_TEST(r.error() == wire::errc::insufficient_buffer);
    BOOST_TEST(e.end_table().error() == wire::errc::insufficient_buffer);
    BOOST_TEST_EQ(span.position(), 8u);
    BOOST_TEST_EQ(wire::as_text(span.written()), "abc,de\r\n");
    // Counting sizes an output first.
    csv::count_sink count;
    csv::encoder c(count);
    BOOST_TEST(c.begin_table());
    BOOST_TEST(c.row({"a", "b\"c"}));
    BOOST_TEST(c.end_table());
    BOOST_TEST_EQ(count.position(), 10u);
    BOOST_TEST_EQ(c.bytes_written(), 10u);
    // A borrowing sink receives field text by reference.
    std::string const value = "x\"y";
    borrowing b;
    csv::encoder l(b);
    BOOST_TEST(l.begin_table());
    BOOST_TEST(l.begin_row());
    BOOST_TEST(l.field(value));
    BOOST_TEST(l.end_row());
    BOOST_TEST(l.end_table());
    BOOST_TEST_EQ(b.out, "\"x\"\"y\"\r\n");
    BOOST_TEST_EQ(b.lent.size(), 2u);
    BOOST_TEST_EQ(b.lent[0], value.data());
    BOOST_TEST_EQ(b.lent[1], value.data() + 2);
    // A Wire packet sink is a borrowing sink.
    wire::packet packet;
    wire::packet_sink ps{&packet};
    csv::encoder p(ps);
    BOOST_TEST(p.begin_table());
    BOOST_TEST(p.row({"q"}));
    BOOST_TEST_EQ(packet.position(), 3u);
}

void pieces() {
    std::string out;
    csv::string_sink sink(out);
    csv::encoder e(sink);
    BOOST_TEST(e.begin_table());
    BOOST_TEST(e.begin_row());
    BOOST_TEST(e.field("first"));
    BOOST_TEST(e.field_part("ab\""));
    BOOST_TEST(e.field_part("\xE2\x82"));  // a sequence split across pieces
    BOOST_TEST(e.field("\254c"));
    BOOST_TEST(e.field_part(""));
    BOOST_TEST(e.field(""));
    BOOST_TEST(e.end_row());
    BOOST_TEST(e.end_table());
    BOOST_TEST_EQ(out, "first,\"ab\"\"\342\202\254c\",\"\"\r\n");
    auto const back = test::read_all(out);
    BOOST_TEST((test::values(back) == table{{"first", "ab\"\342\202\254c", ""}}));
    // An unfinished field cannot end its record.
    out.clear();
    csv::encoder f(sink);
    BOOST_TEST(f.begin_table());
    BOOST_TEST(f.begin_row());
    BOOST_TEST(f.field_part("a"));
    BOOST_TEST(f.end_row().error() == csv::errc::invalid_state);
    // A sequence left open by the last piece.
    csv::encoder g(sink);
    BOOST_TEST(g.begin_table());
    BOOST_TEST(g.begin_row());
    BOOST_TEST(g.field_part("\xE2"));
    BOOST_TEST(g.field("").error() == csv::errc::invalid_utf8);
    // An invalid piece is refused before it is written.
    out.clear();
    csv::encoder h(sink);
    BOOST_TEST(h.begin_table());
    BOOST_TEST(h.begin_row());
    BOOST_TEST(h.field_part("ok"));
    BOOST_TEST(h.field_part("\x01").error() == csv::errc::control_character);
    BOOST_TEST_EQ(out, "\"ok");
    // Budgets count the quotes of a field written in pieces.
    csv::encode_options small;
    small.limits.max_field_bytes = 4;
    out.clear();
    csv::encoder k(sink, small);
    BOOST_TEST(k.begin_table());
    BOOST_TEST(k.begin_row());
    BOOST_TEST(k.field_part("a"));
    BOOST_TEST(k.field_part("b"));
    BOOST_TEST(k.field("c").error() == csv::errc::field_limit_exceeded);
    // Header names written in pieces are checked for duplicates.
    csv::encode_options h2;
    h2.dialect.header = csv::header_row::present;
    out.clear();
    csv::encoder n(sink, h2);
    BOOST_TEST(n.begin_table());
    BOOST_TEST(n.begin_row());
    BOOST_TEST(n.field("ab"));
    BOOST_TEST(n.field_part("a"));
    BOOST_TEST(n.field("b"));
    BOOST_TEST(n.end_row().error() == csv::errc::duplicate_header);
}

void assign_header(bool move_names, bool same, bool from_active, bool to_active) {
    test::counting_resource first;
    test::counting_resource second;
    csv::encode_options h;
    h.dialect.header = csv::header_row::present;
    std::string out;
    using writer = csv::encoder<csv::string_sink>;
    writer target(csv::string_sink(out), h, &first);
    if (to_active) {
        BOOST_TEST(target.begin_table());
        BOOST_TEST(target.begin_row());
        BOOST_TEST(target.field("old"));
    }
    {
        writer source(csv::string_sink(out), h, same ? &first : &second);
        BOOST_TEST(source.begin_table());
        BOOST_TEST(source.begin_row());
        if (from_active) {
            BOOST_TEST(source.field("first"));
        }
        if (move_names) {
            target = std::move(source);
        } else {
            target = source;
        }
    }
    BOOST_TEST_EQ(second.live, 0u);
    if (!from_active) {
        BOOST_TEST(target.field("first"));
    }
    BOOST_TEST(first.live > 0u);
    BOOST_TEST(target.field("first"));
    BOOST_TEST(target.end_row().error() == csv::errc::duplicate_header);
    BOOST_TEST_EQ(second.live, 0u);
}

void header_resources() {
    for (bool const move_names : {false, true}) {
        for (bool const same : {false, true}) {
            for (bool const active : {false, true}) {
                assign_header(move_names, same, active, false);
                assign_header(move_names, same, active, true);
            }
        }
    }
    test::counting_resource original;
    test::counting_resource selected;
    csv::encode_options h;
    h.dialect.header = csv::header_row::present;
    std::string out;
    auto* const previous = std::pmr::set_default_resource(&selected);
    for (bool const active : {false, true}) {
        csv::encoder<csv::string_sink> source(csv::string_sink(out), h, &original);
        BOOST_TEST(source.begin_table());
        BOOST_TEST(source.begin_row());
        if (active) {
            BOOST_TEST(source.field("first"));
        }
        auto const before = original.allocations;
        auto copy = source;
        if (!active) {
            BOOST_TEST(copy.field("first"));
        }
        BOOST_TEST_EQ(original.allocations, before);
        BOOST_TEST(selected.live > 0u);
        BOOST_TEST(copy.field("first"));
        BOOST_TEST(copy.end_row().error() == csv::errc::duplicate_header);
    }
    std::pmr::set_default_resource(previous);
    BOOST_TEST_EQ(selected.live, 0u);
}

void no_header_allocates_nothing() {
    // The encoder keeps header names alone, and constructs their storage with
    // the first one: without a header nothing is allocated from its resource,
    // not even what a standard container allocates for itself (the MSVC
    // STL's checked iterators allocate a proxy, in noexcept constructors
    // where a refusal ends the program), so a resource that refuses every
    // allocation serves.
    test::counting_resource every;
    std::string out;
    csv::string_sink sink(out);
    {
        csv::encoder e(sink, csv::encode_options(), &every);
        BOOST_TEST(e.begin_table());
        BOOST_TEST(e.row({"a", "b\"c"}));
        BOOST_TEST(e.end_table());
        e.reset();
        BOOST_TEST(e.begin_table());
        BOOST_TEST(e.row({"d"}));
        BOOST_TEST(e.end_table());
    }
    BOOST_TEST_EQ(every.allocations, 0u);
    BOOST_TEST_EQ(out, "a,\"b\"\"c\"\r\nd\r\n");
    out.clear();
    csv::encoder refused(sink, csv::encode_options(), std::pmr::null_memory_resource());
    BOOST_TEST(refused.begin_table());
    BOOST_TEST(refused.row({"x", "y"}));
    BOOST_TEST(refused.end_table());
    BOOST_TEST_EQ(out, "x,y\r\n");
    // With a header, the names allocate from the resource.
    csv::encode_options h;
    h.dialect.header = csv::header_row::present;
    out.clear();
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    csv::encoder reject(sink, h, std::pmr::null_memory_resource());
    BOOST_TEST(reject.begin_table());
    BOOST_TEST(reject.row({"name", "length"}).error() == csv::errc::allocation_failure);
    BOOST_TEST(reject.error() == csv::errc::allocation_failure);
#endif
    csv::encoder named(sink, h, &every);
    BOOST_TEST(named.begin_table());
    BOOST_TEST(named.row({"name", "length"}));
    BOOST_TEST(named.end_table());
    BOOST_TEST(every.allocations > 0u);
}

}  // namespace

int main() {
    fixtures();
    quoting();
    dialects();
    misuse();
    budgets();
    sinks();
    pieces();
    header_resources();
    no_header_allocates_nothing();
    return boost::report_errors();
}
