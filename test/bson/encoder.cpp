// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The validating push encoder: every operation, exact bytes, misuse refused
// without repair, first-error retention, reset, limits and its sinks.

#include "build.hpp"
#include "fixtures.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson/encoder.hpp>

#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
using namespace webcpp::test;
using bson::errc;
using vector_sink = bson::append_sink<std::vector<std::byte>>;
using vector_encoder = bson::encoder<vector_sink>;

// The mission fixture, byte for byte.
void fixture_a42() {
    std::vector<std::byte> out;
    vector_sink sink(out);
    vector_encoder e(sink);
    BOOST_TEST(!e.done());
    BOOST_TEST(e.begin_document());
    BOOST_TEST(e.key("a"));
    BOOST_TEST(e.int32(42));
    BOOST_TEST(!e.done());
    BOOST_TEST(e.end_document());
    BOOST_TEST(e.done());
    BOOST_TEST(e.finish());
    BOOST_TEST_EQ(to_hex(out), "0c0000001061002a00000000");
}

// Every operation, checked against the fixture builder's bytes.
void every_operation() {
    bytes const id = hex("0102030405060708090a0b0c");
    bson::object_id oid;
    std::ranges::copy(id, oid.bytes.begin());
    bson::decimal128 dec;
    auto const dec_bytes = hex("0100000000000000000000000000407c");
    std::ranges::copy(dec_bytes, dec.bytes.begin());
    std::vector<std::byte> out;
    vector_sink sink(out);
    vector_encoder e(sink);
    auto const ok = [](auto r) { BOOST_TEST(r); };
    ok(e.begin_document());
    ok(e.key("d"));
    ok(e.float64(-0.0));
    ok(e.key("s"));
    ok(e.string(std::string_view("a\0\xc3\xa9", 4)));
    ok(e.key("o"));
    ok(e.begin_document());
    ok(e.key("n"));
    ok(e.null());
    ok(e.end_document());
    ok(e.key("a"));
    ok(e.begin_array());
    ok(e.int32(1));
    ok(e.begin_array());
    ok(e.end_array());
    ok(e.boolean(true));
    ok(e.end_array());
    ok(e.key("b"));
    ok(e.binary(hex("0102"), 0x80));
    ok(e.key("g"));
    ok(e.binary({}));
    ok(e.key("B"));
    ok(e.binary(hex("ffff"), bson::binary_subtype::binary_old));
    ok(e.key("u"));
    ok(e.undefined());
    ok(e.key("i"));
    ok(e.object_id(oid));
    ok(e.key("f"));
    ok(e.boolean(false));
    ok(e.key("t"));
    ok(e.datetime(-1));
    ok(e.key("r"));
    ok(e.regex("^x", "imsux"));
    ok(e.key("p"));
    ok(e.db_pointer("db.c", oid));
    ok(e.key("j"));
    ok(e.javascript("f()"));
    ok(e.key("y"));
    ok(e.symbol("sym"));
    ok(e.key("w"));
    ok(e.begin_code_with_scope("x"));
    ok(e.begin_document());
    ok(e.key("x"));
    ok(e.int32(1));
    ok(e.end_document());
    ok(e.end_code_with_scope());
    ok(e.key("T"));
    ok(e.timestamp({.increment = 42, .seconds = 123456789}));
    ok(e.key("l"));
    ok(e.int64(std::numeric_limits<std::int64_t>::min()));
    ok(e.key("D"));
    ok(e.decimal128(dec));
    ok(e.key("m"));
    ok(e.min_key());
    ok(e.key("M"));
    ok(e.max_key());
    ok(e.end_document());
    BOOST_TEST(e.done());
    auto const expected = doc({
        elem(0x01, "d", le(0x8000000000000000ULL, 8)),
        elem(0x02, "s", str(std::string_view("a\0\xc3\xa9", 4))),
        elem(0x03, "o", doc({elem(0x0a, "n", {})})),
        elem(0x04, "a",
             doc({elem(0x10, "0", i32(1)), elem(0x04, "1", doc({})), elem(0x08, "2", byte1(1))})),
        elem(0x05, "b", binary(0x80, hex("0102"))),
        elem(0x05, "g", binary(0, {})),
        elem(0x05, "B", hex("06000000 02 02000000 ffff")),
        elem(0x06, "u", {}),
        elem(0x07, "i", id),
        elem(0x08, "f", byte1(0)),
        elem(0x09, "t", le(0xffffffffffffffffULL, 8)),
        elem(0x0b, "r", cat({cstr("^x"), cstr("imsux")})),
        elem(0x0c, "p", cat({str("db.c"), id})),
        elem(0x0d, "j", str("f()")),
        elem(0x0e, "y", str("sym")),
        elem(0x0f, "w", code_with_scope("x", doc({elem(0x10, "x", i32(1))}))),
        elem(0x11, "T", le((std::uint64_t{123456789} << 32U) | 42U, 8)),
        elem(0x12, "l", le(0x8000000000000000ULL, 8)),
        elem(0x13, "D", dec_bytes),
        elem(0xff, "m", {}),
        elem(0x7f, "M", {}),
    });
    BOOST_TEST_EQ(to_hex(out), to_hex(expected));
    // And the readers accept it.
    BOOST_TEST(via_view(out).ok);
}

// Each fixture is reproduced bit for bit from its own events.
void round_trips() {
    for (auto const& input : valid_fixtures()) {
        error_code ec;
        auto const out = reencode(input, ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(to_hex(out), to_hex(input));
    }
}

template <class F>
void expect_refusal(F&& misuse, errc why) {
    std::vector<std::byte> out;
    vector_sink sink(out);
    vector_encoder e(sink);
    auto const r = misuse(e);
    BOOST_TEST(!r);
    if (!r) {
        BOOST_TEST(r.error() == why);
    }
    // The first failure is kept: every later call returns it.
    BOOST_TEST(e.error() == why);
    BOOST_TEST(e.null().error() == why);
    BOOST_TEST(e.end_document().error() == why);
    BOOST_TEST(!e.done());
    BOOST_TEST(e.finish().error() == why);
    // Reset forgets the failure; the sink keeps its bytes and a new root follows.
    e.reset();
    BOOST_TEST(!e.error());
    auto const before = out.size();
    BOOST_TEST(e.begin_document());
    BOOST_TEST(e.end_document());
    BOOST_TEST(e.done());
    BOOST_TEST_EQ(to_hex(bson::byte_view(out).subspan(before)), "0500000000");
}

// Misplaced and invalid calls are refused without repair.
void misuse() {
    using enc = vector_encoder;
    expect_refusal([](enc& e) { return e.int32(1); }, errc::root_not_document);
    expect_refusal([](enc& e) { return e.begin_array(); }, errc::root_not_document);
    expect_refusal([](enc& e) { return e.key("a"); }, errc::unexpected_key);
    expect_refusal([](enc& e) { return e.end_document(); }, errc::invalid_state);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            return e.int32(1);
        },
        errc::missing_key);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("a");
            return e.key("b");
        },
        errc::unexpected_key);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("a");
            return e.end_document();
        },
        errc::invalid_state);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("a");
            (void)e.begin_array();
            return e.key("0");
        },
        errc::unexpected_key);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            return e.end_array();
        },
        errc::invalid_state);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.end_document();
            return e.begin_document();
        },
        errc::invalid_state);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            return e.key(std::string_view("a\0b", 3));
        },
        errc::embedded_null);
    // The same in an embedded document and in the scope of a code with scope.
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("d");
            (void)e.begin_document();
            return e.key(std::string_view("a\0b", 3));
        },
        errc::embedded_null);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("a");
            (void)e.begin_array();
            (void)e.begin_document();
            return e.key(std::string_view("\0", 1));
        },
        errc::embedded_null);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("w");
            (void)e.begin_code_with_scope("f");
            (void)e.begin_document();
            return e.key(std::string_view("x\0", 2));
        },
        errc::embedded_null);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            return e.key("\xff");
        },
        errc::invalid_utf8);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("s");
            return e.string("\xc3");
        },
        errc::invalid_utf8);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("r");
            return e.regex(std::string_view("a\0", 2), "");
        },
        errc::embedded_null);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("r");
            return e.regex("a", std::string_view("i\0", 2));
        },
        errc::embedded_null);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("r");
            return e.regex("a", "mi");
        },
        errc::unsorted_regex_options);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("r");
            return e.regex("a", "ii");
        },
        errc::unsorted_regex_options);
    // A code with scope takes exactly one scope document.
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("w");
            (void)e.begin_code_with_scope("x");
            return e.end_code_with_scope();
        },
        errc::invalid_state);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("w");
            (void)e.begin_code_with_scope("x");
            return e.int32(1);
        },
        errc::invalid_state);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("w");
            (void)e.begin_code_with_scope("x");
            (void)e.begin_document();
            (void)e.end_document();
            return e.begin_document();
        },
        errc::invalid_state);
    expect_refusal(
        [](enc& e) {
            (void)e.begin_document();
            (void)e.key("w");
            (void)e.begin_code_with_scope("x");
            return e.key("k");
        },
        errc::unexpected_key);
    // An unfinished root is reported by finish().
    std::vector<std::byte> out;
    vector_sink sink(out);
    vector_encoder e(sink);
    (void)e.begin_document();
    BOOST_TEST(e.finish().error() == errc::incomplete_document);
}

// Limits of the output, and the format's own int32 ceiling.
void limits() {
    using enc = vector_encoder;
    auto const run = [](bson::encode_options const& o, auto&& ops) {
        std::vector<std::byte> out;
        vector_sink sink(out);
        enc e(sink, o);
        return ops(e);
    };
    bson::encode_options o;
    o.limits.max_depth = 2;
    BOOST_TEST(run(o, [](enc& e) {
                   (void)e.begin_document();
                   (void)e.key("a");
                   (void)e.begin_array();
                   return e.begin_array();
               }).error() == errc::depth_limit_exceeded);
    o = {};
    o.limits.max_document_size = 12;
    BOOST_TEST(run(o, [](enc& e) {
        (void)e.begin_document();
        (void)e.key("a");
        (void)e.int32(42);
        return e.end_document();
    }));
    o.limits.max_document_size = 11;
    BOOST_TEST(run(o, [](enc& e) {
                   (void)e.begin_document();
                   (void)e.key("a");
                   return e.int32(42);
               }).error() == errc::document_too_large);
    o = {};
    o.limits.max_key_size = 1;
    BOOST_TEST(run(o, [](enc& e) {
                   (void)e.begin_document();
                   return e.key("ab");
               }).error() == errc::size_limit_exceeded);
    o = {};
    o.limits.max_string_size = 2;
    BOOST_TEST(run(o, [](enc& e) {
                   (void)e.begin_document();
                   (void)e.key("s");
                   return e.string("abc");
               }).error() == errc::size_limit_exceeded);
    o = {};
    o.limits.max_binary_size = 1;
    BOOST_TEST(run(o, [](enc& e) {
                   (void)e.begin_document();
                   (void)e.key("b");
                   return e.binary(hex("0102"));
               }).error() == errc::size_limit_exceeded);
    o = {};
    o.limits.max_elements = 1;
    BOOST_TEST(run(o, [](enc& e) {
                   (void)e.begin_document();
                   (void)e.key("a");
                   (void)e.begin_array();
                   (void)e.null();
                   return e.null();
               }).error() == errc::element_limit_exceeded);
    o = {};
    o.limits.max_total_elements = 2;
    BOOST_TEST(run(o, [](enc& e) {
                   (void)e.begin_document();
                   (void)e.key("a");
                   (void)e.begin_array();
                   (void)e.null();
                   return e.null();
               }).error() == errc::element_limit_exceeded);
    // The 16 MiB MongoDB policy is a limit value, not a format rule.
    o = {};
    o.limits.max_document_size = bson::mongodb_max_document_size;
    std::string big(bson::mongodb_max_document_size, 'x');
    BOOST_TEST(run(o, [&](enc& e) {
                   (void)e.begin_document();
                   (void)e.key("s");
                   return e.string(big);
               }).error() == errc::document_too_large);
    BOOST_TEST(run({}, [&](enc& e) {
        (void)e.begin_document();
        (void)e.key("s");
        (void)e.string(big);
        return e.end_document();
    }));
}

// Sinks: caller storage, growable containers, counting; a full span is a sink error.
void sinks() {
    std::array<std::byte, 12> exact{};
    bson::span_sink fits(exact);
    bson::encoder<bson::span_sink> a(fits);
    BOOST_TEST(a.begin_document() && a.key("a") && a.int32(42) && a.end_document());
    BOOST_TEST_EQ(to_hex(fits.written()), "0c0000001061002a00000000");
    std::array<std::byte, 11> small{};
    bson::span_sink tight(small);
    bson::encoder<bson::span_sink> b(tight);
    BOOST_TEST(b.begin_document() && b.key("a") && b.int32(42));
    auto const r = b.end_document();
    BOOST_TEST(!r);
    BOOST_TEST(r.error() == webcpp::wire::errc::insufficient_buffer);
    BOOST_TEST(b.error() == webcpp::wire::errc::insufficient_buffer);
    BOOST_TEST(!b.done());
    // A std::string container and a counting pass give the same size.
    std::string text;
    bson::append_sink<std::string> chars(text);
    bson::encoder<bson::append_sink<std::string>> c(chars);
    bson::count_sink counter;
    bson::encoder<bson::count_sink> d(counter);
    BOOST_TEST(c.begin_document() && c.key("k") && c.string("value") && c.end_document());
    BOOST_TEST(d.begin_document() && d.key("k") && d.string("value") && d.end_document());
    BOOST_TEST_EQ(text.size(), counter.position());
    BOOST_TEST(d.done());
    // A root appended after other bytes measures itself from its own start.
    std::vector<std::byte> prefixed{std::byte{0xaa}};
    vector_sink tail(prefixed);
    vector_encoder p(tail);
    BOOST_TEST(p.begin_document() && p.end_document());
    BOOST_TEST_EQ(to_hex(prefixed), "aa0500000000");
}

}  // namespace

int main() {
    fixture_a42();
    every_operation();
    round_trips();
    misuse();
    limits();
    sinks();
    return boost::report_errors();
}
