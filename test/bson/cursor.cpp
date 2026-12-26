// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull cursor: priming, next, skip, done, sticky failure and framing,
// and its wire::event_cursor adapter driven by a generic algorithm.

#include "fixtures.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson/cursor.hpp>
#include <webcpp/data_formats/bson/wire_cursor.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <cstddef>
#include <string>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using namespace webcpp::test;
using bson::errc;
using bson::event_kind;

// The constructor primes: current() is the first event.
void priming() {
    auto const input = valid_fixtures().front();
    error_code ec;
    bson::cursor const c(input, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(!c.done());
    BOOST_TEST(c.current().kind == event_kind::document_begin);
    BOOST_TEST_EQ(c.position(), 4u);
    BOOST_TEST(c.input().data() == input.data());
    // A failure before the first event leaves the cursor done, with the error.
    auto const bad = hex("ffffffff 10 6100 2a000000 00");
    bson::cursor const f(bad, ec);
    BOOST_TEST(ec == errc::negative_length);
    BOOST_TEST(f.done());
    BOOST_TEST(f.error() == errc::negative_length);
    BOOST_TEST_EQ(f.error_offset(), 0u);
#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
    bool thrown = false;
    try {
        bson::cursor const t(bad);
    } catch (boost::system::system_error const& e) {
        thrown = e.code() == errc::negative_length;
    }
    BOOST_TEST(thrown);
    bson::cursor const fine(input);
    BOOST_TEST(fine.current().kind == event_kind::document_begin);
#endif
}

// next() walks every event once; normal exhaustion is done() with no error.
void next_and_done() {
    for (auto const& input : valid_fixtures()) {
        auto const r = via_cursor(input);
        BOOST_TEST(r.ok);
        BOOST_TEST_EQ(r.trace, via_parser(input).trace);
        error_code ec;
        bson::cursor c(input, ec);
        std::size_t events = 0;
        while (!c.done()) {
            ++events;
            c.next(ec);
        }
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(c.position(), input.size());
        // next() after the end stays at the end.
        c.next(ec);
        BOOST_TEST(!ec);
        BOOST_TEST(c.done());
        BOOST_TEST(events >= 2);
    }
}

// Failures are sticky and located; a truncated buffer is never a normal end.
void sticky_failure() {
    for (auto const& b : broken_fixtures()) {
        error_code ec;
        bson::cursor c(b.input, ec);
        while (!ec && !c.done()) {
            c.next(ec);
        }
        BOOST_TEST(ec == b.code);
        BOOST_TEST_EQ(c.error_offset(), b.offset);
        BOOST_TEST(c.done());
        error_code again;
        c.next(again);
        BOOST_TEST(again == ec);
        c.skip(again);
        BOOST_TEST(again == ec);
    }
    // Trailing bytes are reported after the root's end event.
    auto with = valid_fixtures().front();
    with.push_back(std::byte{0});
    error_code ec;
    bson::cursor c(with, ec);
    for (int i = 0; i < 3; ++i) {
        c.next(ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(c.current().kind == event_kind::document_end);
    c.next(ec);
    BOOST_TEST(ec == errc::trailing_data);
    BOOST_TEST_EQ(c.error_offset(), 12u);
}

// skip() consumes whole documents, arrays and code with scope, validating them.
void skip() {
    auto const input = valid_fixtures()[3];  // {"o": {"a": [null, true]}, "after": 7}
    error_code ec;
    bson::cursor c(input, ec);
    c.next(ec);  // key "o"
    BOOST_TEST(c.current().kind == event_kind::key);
    c.skip(ec);  // a key is one event
    BOOST_TEST(c.current().kind == event_kind::document_begin);
    c.skip(ec);
    BOOST_TEST(!ec);
    BOOST_TEST(c.current().kind == event_kind::key);
    BOOST_TEST_EQ(c.current().text(), "after");
    c.next(ec);
    c.skip(ec);  // a scalar is one event
    BOOST_TEST(c.current().kind == event_kind::document_end);
    c.skip(ec);  // an end event is one event
    BOOST_TEST(c.done());
    BOOST_TEST(!ec);
    // Skipping the root consumes everything.
    bson::cursor whole(input, ec);
    whole.skip(ec);
    BOOST_TEST(whole.done());
    BOOST_TEST(!ec);
    // A code with scope is skipped from its begin event through its end.
    auto const w = valid_fixtures()[7];
    bson::cursor s(w, ec);
    s.next(ec);
    s.next(ec);
    BOOST_TEST(s.current().kind == event_kind::code_with_scope_begin);
    s.skip(ec);
    BOOST_TEST(s.current().kind == event_kind::key);
    BOOST_TEST_EQ(s.current().text(), "z");
    // A malformed subtree fails while skipped, as it would while read.
    auto const bad = hex("14000000 03 6100 0c000000 10 6100 2a000000 01 00");
    bson::cursor m(bad, ec);
    m.next(ec);
    m.next(ec);
    m.skip(ec);
    BOOST_TEST(ec == errc::invalid_terminator);
    BOOST_TEST_EQ(m.error_offset(), 18u);
}

// Sequence framing reads consecutive documents and ends normally at the input's end.
void sequences() {
    auto const fixtures = valid_fixtures();
    bytes all;
    std::string expected;
    for (auto const& f : fixtures) {
        all.insert(all.end(), f.begin(), f.end());
        expected += via_parser(f).trace;
    }
    auto const r = via_cursor(all, bson::parse_options(), bson::framing::sequence);
    BOOST_TEST(r.ok);
    BOOST_TEST_EQ(r.trace, expected);
    // Offsets are absolute across documents.
    error_code ec;
    bson::cursor c(all, ec, bson::parse_options(), bson::framing::sequence);
    std::size_t roots = 0;
    while (!c.done()) {
        if (c.current().kind == event_kind::document_begin && c.current().depth == 0) {
            BOOST_TEST_EQ(c.current().length, fixtures[roots].size());
            ++roots;
        }
        c.next(ec);
    }
    BOOST_TEST_EQ(roots, fixtures.size());
    // Zero documents is a normal, empty sequence; a single framing needs one.
    BOOST_TEST(via_cursor({}, {}, bson::framing::sequence).ok);
    BOOST_TEST(via_cursor({}, {}, bson::framing::single).code == errc::incomplete_document);
    // A truncated last document is an error with an absolute offset.
    auto cut = all;
    cut.resize(cut.size() - 1);
    auto const t = via_cursor(cut, bson::parse_options(), bson::framing::sequence);
    BOOST_TEST(t.code == errc::document_overrun);
    BOOST_TEST_EQ(t.offset, all.size() - fixtures.back().size());
    auto tail = all;
    tail.push_back(std::byte{5});
    auto const i = via_cursor(tail, bson::parse_options(), bson::framing::sequence);
    BOOST_TEST(i.code == errc::incomplete_document);
    BOOST_TEST_EQ(i.offset, all.size());
    // Single framing refuses the second document as trailing data.
    auto const s = via_cursor(all, bson::parse_options(), bson::framing::single);
    BOOST_TEST(s.code == errc::trailing_data);
    BOOST_TEST_EQ(s.offset, fixtures.front().size());
}

/** A generic visitor that prints keys, with their depth, and counts values. */
struct key_printer {
    std::string out;
    std::size_t values{};

    wire::flow operator()(wire::event const& e, error_code& /*unused*/) {
        if (e.where == wire::position::key) {
            out += std::to_string(e.depth) + ":" + std::string(wire::as_text(e.data)) + " ";
        } else if (e.kind != wire::event_kind::end_map && e.kind != wire::event_kind::end_array) {
            ++values;
        }
        return wire::flow::next;
    }
};

// One generic Wire algorithm over the BSON cursor.
void wire_drive() {
    static_assert(wire::event_cursor<bson::wire_cursor>);
    auto const input = valid_fixtures()[3];
    error_code ec;
    bson::wire_cursor c(input, ec);
    require(BOOST_TEST(!ec));
    key_printer v;
    auto const status = wire::drive(c, v, ec);
    BOOST_TEST(status == wire::drive_status::completed);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(v.out, "1:o 2:a 1:after ");
    BOOST_TEST_EQ(v.values, 6u);

    // Every fixture maps to generic events with keys at key positions.
    for (auto const& f : valid_fixtures()) {
        bson::wire_cursor w(f, ec);
        key_printer p;
        BOOST_TEST(wire::drive(w, p, ec) == wire::drive_status::completed);
        BOOST_TEST(!ec);
    }

    // The mapping keeps full information.
    auto const every = valid_fixtures()[5];
    bson::wire_cursor m(every, ec);
    std::vector<wire::event> events;
    while (!m.done()) {
        events.push_back(m.current());
        m.next(ec);
    }
    BOOST_TEST(!ec);
    // { u: undefined, i: oid, t: datetime, n: null, T: timestamp, D: decimal, m, M }
    require(BOOST_TEST_EQ(events.size(), 18u));
    BOOST_TEST(events[2].kind == wire::event_kind::undefined);
    BOOST_TEST(events[4].kind == wire::event_kind::native);
    BOOST_TEST_EQ(events[4].subtype, 0x07);
    BOOST_TEST_EQ(events[4].data.size(), 12u);
    BOOST_TEST_EQ(events[4].offset, 10u);
    BOOST_TEST(events[6].kind == wire::event_kind::native);
    BOOST_TEST_EQ(events[6].subtype, 0x09);
    BOOST_TEST(events[8].kind == wire::event_kind::null);
    BOOST_TEST_EQ(events[12].subtype, 0x13);
    BOOST_TEST_EQ(events[12].data.size(), 16u);
    BOOST_TEST_EQ(events[14].subtype, 0xff);
    BOOST_TEST_EQ(events[16].subtype, 0x7f);
    BOOST_TEST(events[17].kind == wire::event_kind::end_map);
    BOOST_TEST(events[17].where == wire::position::root);

    // Integers, doubles, strings, binaries and compound natives.
    auto const mixed = valid_fixtures()[2];
    bson::wire_cursor x(mixed, ec);
    x.next(ec);
    x.next(ec);
    BOOST_TEST(x.current().kind == wire::event_kind::floating);
    BOOST_TEST_EQ(x.current().width, 64);
    BOOST_TEST_EQ(x.current().argument, 0x8000000000000000ULL);
    x.next(ec);
    x.next(ec);
    BOOST_TEST(x.current().kind == wire::event_kind::text);
    BOOST_TEST_EQ(x.current().data.size(), 12u);
    x.next(ec);
    x.next(ec);
    BOOST_TEST(x.current().kind == wire::event_kind::integer);
    BOOST_TEST(x.current().negative);
    BOOST_TEST_EQ(x.current().argument, 0u);
    BOOST_TEST_EQ(x.current().subtype, 0x12);
    auto const a42 = valid_fixtures().front();
    bson::wire_cursor i(a42, ec);
    i.next(ec);
    i.next(ec);
    BOOST_TEST(i.current().kind == wire::event_kind::integer);
    BOOST_TEST_EQ(i.current().argument, 42u);
    BOOST_TEST_EQ(i.current().subtype, 0x10);

    auto const bins = valid_fixtures()[4];
    bson::wire_cursor b(bins, ec);
    std::vector<wire::event> be;
    while (!b.done()) {
        be.push_back(b.current());
        b.next(ec);
    }
    require(BOOST_TEST_EQ(be.size(), 8u));
    BOOST_TEST(be[2].kind == wire::event_kind::bytes);
    BOOST_TEST(be[4].kind == wire::event_kind::extension);
    BOOST_TEST_EQ(be[4].subtype, 2);
    BOOST_TEST_EQ(to_hex(be[4].data), "ffff");
    BOOST_TEST(be[6].kind == wire::event_kind::extension);
    BOOST_TEST_EQ(be[6].subtype, 0x80);

    auto const compound = valid_fixtures()[6];
    bson::wire_cursor k(compound, ec);
    std::vector<wire::event> ke;
    while (!k.done()) {
        ke.push_back(k.current());
        k.next(ec);
    }
    require(BOOST_TEST_EQ(ke.size(), 10u));
    // A compound value retains its first byte after reading the final component.
    BOOST_TEST_EQ(ke[2].offset, 7u);
    BOOST_TEST_EQ(ke[4].offset, 19u);
    // The regex's native data is its exact encoding: both cstrings.
    BOOST_TEST_EQ(ke[2].subtype, 0x0b);
    BOOST_TEST_EQ(to_hex(ke[2].data), to_hex(cat({cstr("^ab\xc3\xa9"), cstr("ix")})));
    BOOST_TEST_EQ(to_hex(ke[4].data), to_hex(cat({str("db.c"), hex("0102030405060708090a0b0c")})));
    BOOST_TEST_EQ(to_hex(ke[6].data), to_hex(str("f()")));
    BOOST_TEST_EQ(ke[8].subtype, 0x0e);

    // A code with scope is one native event; its scope is still checked.
    auto const w = valid_fixtures()[7];
    bson::wire_cursor s(w, ec);
    s.next(ec);
    s.next(ec);
    BOOST_TEST(s.current().kind == wire::event_kind::native);
    BOOST_TEST_EQ(s.current().subtype, 0x0f);
    BOOST_TEST_EQ(s.current().offset, 7u);
    BOOST_TEST(s.native().current().kind == event_kind::code_with_scope_end);
    s.next(ec);
    BOOST_TEST(s.current().kind == wire::event_kind::text);
    BOOST_TEST_EQ(wire::as_text(s.current().data), "z");

    // skip() on a generic begin event keeps positions consistent.
    bson::wire_cursor sk(input, ec);
    sk.next(ec);
    sk.next(ec);
    BOOST_TEST(sk.current().kind == wire::event_kind::begin_map);
    sk.skip(ec);
    BOOST_TEST(sk.current().where == wire::position::key);
    BOOST_TEST_EQ(wire::as_text(sk.current().data), "after");
    sk.next(ec);
    BOOST_TEST(sk.current().where == wire::position::value);
    sk.next(ec);
    BOOST_TEST(sk.current().where == wire::position::root);

    // Errors reach the generic algorithm, including failures inside a scope.
    for (auto const& bad : broken_fixtures()) {
        bson::wire_cursor e(bad.input, ec);
        key_printer none;
        BOOST_TEST(wire::drive(e, none, ec) == wire::drive_status::failed);
        BOOST_TEST(ec == bad.code);
    }
}

}  // namespace

int main() {
    priming();
    next_and_done();
    sticky_failure();
    skip();
    sequences();
    wire_drive();
    return boost::report_errors();
}
