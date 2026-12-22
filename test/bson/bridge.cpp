// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The bridge: generic events from the BSON wire_cursor forwarded into the
// push encoder reproduce canonical input byte for byte, through
// adapters::forward and through plain wire::forward alike, which passes an
// integer's subtype to the event writer's integer(negative, argument,
// subtype); every event BSON cannot hold exactly is refused with
// unsupported_value without writing.

#include <webcpp/data_formats/bson/codecs.hpp>
#include "../support/result.hpp"

#include "build.hpp"
#include "fixtures.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/core/lightweight_test.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using namespace webcpp::test;
using bson::errc;

namespace {

using sink_type = bson::append_sink<bytes>;
using encoder_type = bson::encoder<sink_type>;
using writer_type = bson::adapters::event_writer<sink_type>;

/** Copy a document through generic events, with adapters::encoder_visitor or, when
    through_wire is set, with plain wire::encoder_visitor (wire::forward). */
bytes copy(bytes const& input, error_code& ec, bool through_wire = false) {
    bytes out;
    sink_type sink(out);
    encoder_type e(sink);
    writer_type w{e};
    bson::wire_cursor in(input, ec);
    if (ec) {
        return out;
    }
    bson::adapters::encoder_visitor<writer_type> bson_visitor{w};
    wire::encoder_visitor<writer_type> wire_visitor{w};
    auto const status =
        through_wire ? wire::drive(in, wire_visitor, ec) : wire::drive(in, bson_visitor, ec);
    BOOST_TEST(ec || status == wire::drive_status::completed);
    if (!ec && !e.done()) {
        ec = errc::incomplete_document;
    }
    return out;
}

void lossless() {
    std::size_t copied = 0;
    for (auto const& input : valid_fixtures()) {
        error_code ec;
        auto const out = copy(input, ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(to_hex(out), to_hex(input));
        ++copied;
    }
    BOOST_TEST_EQ(copied, valid_fixtures().size());
    // Typed output copies exactly too.
    error_code ec;
    std::map<std::string, std::int64_t> const source{{"a", 1}, {"b", -1}};
    auto const typed = test_support::take(webcpp::codecs::encode(bson::format(), source), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(copy(typed, ec) == typed);
    BOOST_TEST(!ec);
    // Every native type, deprecated ones included, and nested code with scope.
    auto const natives = doc({
        elem(0x06, "u", {}),
        elem(0x07, "o", hex("0102030405060708090a0b0c")),
        elem(0x09, "t", le(static_cast<std::uint64_t>(-5), 8)),
        elem(0x0b, "r", cat({cstr("a.c"), cstr("imsux")})),
        elem(0x0c, "p", cat({str("db.c"), hex("0c0b0a090807060504030201")})),
        elem(0x0d, "j", str("x()")),
        elem(0x0e, "y", str("sym")),
        elem(0x0f, "w",
             code_with_scope(
                 "x",
                 doc({
                     elem(0x0f, "in", code_with_scope("", doc({}))),
                     elem(0x04, "a", doc({elem(0x10, "0", i32(1))})),
                     elem(0x0b, "r", cat({cstr("long.expression.pattern"), cstr("im")})),
                     elem(0x0c, "p",
                          cat({str("database.collection.name"), hex("0102030405060708090a0b0c")})),
                 }))),
        elem(0x11, "T", le(0xfffffffe00000001ULL, 8)),
        elem(0x13, "D", hex("ffffffffffffffffffffffffffffff7e")),
        elem(0xff, "m", {}),
        elem(0x7f, "M", {}),
        elem(0x05, "v", binary(9, hex("2700"))),
        elem(0x05, "old", cat({i32(7), byte1(2), i32(3), hex("010203")})),
    });
    BOOST_TEST_EQ(to_hex(copy(natives, ec)), to_hex(natives));
    BOOST_TEST(!ec);
}

/** Forward one event after a prefix that places it as a value. */
error_code forward_value(wire::event const& e, bool through_wire = false) {
    bytes out;
    sink_type sink(out);
    encoder_type enc(sink);
    writer_type w{enc};
    error_code ec;
    BOOST_TEST(enc.begin_document().has_value());
    BOOST_TEST(enc.key("k").has_value());
    if (through_wire) {
        wire::forward(e, w, ec);
    } else {
        bson::adapters::forward(e, w, ec);
    }
    return ec;
}

wire::event native(std::int64_t type, bytes const& data) {
    static bytes storage;
    storage = data;
    wire::event e{};
    e.kind = wire::event_kind::native;
    e.subtype = type;
    e.data = storage;
    return e;
}

void lossy() {
    using wire::event_kind;
    // Integers beyond int64, in both directions.
    BOOST_TEST(forward_value(wire::make_unsigned((std::numeric_limits<std::uint64_t>::max)())) ==
               errc::unsupported_value);
    auto below = wire::make_integer(0);
    below.negative = true;
    below.argument = std::uint64_t{1} << 63U;
    BOOST_TEST(forward_value(below) == errc::unsupported_value);
    // An int32 type byte on a value that needs int64.
    auto big32 = wire::make_integer(static_cast<std::int64_t>(std::uint64_t{1} << 40U));
    big32.subtype = 0x10;
    BOOST_TEST(forward_value(big32) == errc::unsupported_value);
    // Floats of another width keep their width elsewhere: BSON has only 64 bits.
    wire::event half{};
    half.kind = event_kind::floating;
    half.width = 16;
    half.argument = 0x3c00;
    BOOST_TEST(forward_value(half) == errc::unsupported_value);
    half.width = 32;
    BOOST_TEST(forward_value(half) == errc::unsupported_value);
    // Tags, big decimals and fragments have no BSON form.
    wire::event tag{};
    tag.kind = event_kind::tag;
    tag.argument = 1;
    BOOST_TEST(forward_value(tag) == errc::unsupported_value);
    BOOST_TEST(forward_value(tag, true) == wire::errc::unsupported_value);
    wire::event big{};
    big.kind = event_kind::decimal;
    big.data = bson::as_bytes("18446744073709551616");
    BOOST_TEST(forward_value(big) == errc::unsupported_value);
    auto part = wire::make_text("ab");
    part.partial = true;
    BOOST_TEST(forward_value(part) == errc::unsupported_value);
    // Extension codes outside a binary subtype.
    for (std::int64_t code : {-1, 0, 256}) {
        wire::event ext{};
        ext.kind = event_kind::extension;
        ext.subtype = code;
        BOOST_TEST(forward_value(ext) == errc::unsupported_value);
    }
    // Native events: a foreign code, and malformed encodings of BSON codes.
    BOOST_TEST(forward_value(native(0x14, {})) == errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x07, hex("f4"))) == errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x09, hex("01020304"))) == errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x0b, cat({raw("abc"), byte1(0)}))) == errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x0b, cat({cstr("a"), cstr("i"), cstr("m")}))) ==
               errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x0d, cat({i32(5), raw("ab"), byte1(0)}))) ==
               errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x0c, str("db"))) == errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x0f, code_with_scope("x", hex("05000000 01")))) ==
               errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x0f, cat({i32(99), str("x"), doc({})}))) ==
               errc::unsupported_value);
    BOOST_TEST(forward_value(native(0x7f, hex("00"))) == errc::unsupported_value);
    // The encoder keeps its own checks: unsorted regex options are refused, not sorted.
    BOOST_TEST(forward_value(native(0x0b, cat({cstr("a"), cstr("mi")}))) ==
               errc::unsorted_regex_options);
    BOOST_TEST(forward_value(native(0x0d, str("\xff"))) == errc::invalid_utf8);
}

// A cursor can fail after delivering the first event of the scope. No
// previously supplied key or array index may be consumed by that failure.
void refused_scope() {
    auto const malformed = hex("05000000 01");
    auto const extra = cat({doc({}), byte1(0)});
    auto const nested = doc({elem(0x10, "valid", i32(1)), elem(0x03, "bad", malformed)});
    for (auto const& scope : {malformed, extra, nested}) {
        auto const payload = code_with_scope("x", scope);
        wire::event event{};
        event.kind = wire::event_kind::native;
        event.subtype = 0x0f;
        event.data = payload;
        for (bool const generic : {false, true}) {
            for (bool const array : {false, true}) {
                bytes out;
                sink_type sink(out);
                encoder_type enc(sink);
                writer_type writer{enc};
                BOOST_TEST(enc.begin_document().has_value());
                BOOST_TEST(enc.key("k").has_value());
                if (array) {
                    BOOST_TEST(enc.begin_array().has_value());
                }
                auto const prefix = out;
                error_code ec;
                if (generic) {
                    wire::forward(event, writer, ec);
                } else {
                    bson::adapters::forward(event, writer, ec);
                }
                BOOST_TEST(ec == errc::unsupported_value);
                BOOST_TEST_EQ(sink.position(), prefix.size());
                BOOST_TEST(out == prefix);
                BOOST_TEST(!enc.error());
                BOOST_TEST(!enc.expects_key());
                BOOST_TEST(enc.int32(7).has_value());
                if (array) {
                    BOOST_TEST(enc.end_array().has_value());
                }
                BOOST_TEST(enc.end_document().has_value());
                BOOST_TEST(enc.done());
                auto const expected = array ? elem(0x04, "k", doc({elem(0x10, "0", i32(7))}))
                                            : elem(0x10, "k", i32(7));
                BOOST_TEST(out == doc({expected}));
            }
        }
    }
}

void placement() {
    bytes out;
    sink_type sink(out);
    encoder_type enc(sink);
    writer_type w{enc};
    error_code ec;
    // A BSON root is a document: text or an array at the root is refused by the encoder.
    bson::adapters::forward(wire::make_text("root"), w, ec);
    BOOST_TEST(ec == errc::root_not_document);
    enc.reset();
    ec.clear();
    wire::event open{};
    open.kind = wire::event_kind::begin_map;
    bson::adapters::forward(open, w, ec);
    BOOST_TEST(!ec);
    // Inside a document text alternates between keys and values.
    bson::adapters::forward(wire::make_text("k"), w, ec);
    bson::adapters::forward(wire::make_text("v"), w, ec);
    bson::adapters::forward(wire::make_text("n"), w, ec);
    bson::adapters::forward(wire::make_integer(7), w, ec);
    wire::event close{};
    close.kind = wire::event_kind::end_map;
    bson::adapters::forward(close, w, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(enc.done());
    BOOST_TEST_EQ(to_hex(out), to_hex(doc({elem(0x02, "k", str("v")), elem(0x10, "n", i32(7))})));
}

void type_bytes() {
    // adapters::forward keeps int64 for a small value read from an int64.
    auto const input = doc({elem(0x12, "l", le(1, 8)), elem(0x10, "i", i32(1))});
    error_code ec;
    BOOST_TEST(copy(input, ec) == input);
    BOOST_TEST(!ec);
    // wire::forward passes the integer's subtype too, so the generic bridge
    // keeps the int64 as well.
    error_code generic;
    BOOST_TEST(copy(input, generic, true) == input);
    BOOST_TEST(!generic);
    // Values beyond int32 still take int64 without a type byte.
    BOOST_TEST(forward_value(wire::make_integer(static_cast<std::int64_t>(std::uint64_t{1} << 40U)),
                             true) == error_code{});
}

/** The document {"k": value} that one integer event becomes through plain wire::forward;
    on a refusal, nothing is written for the value. */
bytes forwarded_integer(std::int64_t value, std::int64_t subtype, error_code& ec) {
    bytes out;
    sink_type sink(out);
    encoder_type enc(sink);
    writer_type w{enc};
    ec.clear();
    BOOST_TEST(enc.begin_document().has_value());
    BOOST_TEST(enc.key("k").has_value());
    auto const before = out.size();
    auto e = wire::make_integer(value);
    e.subtype = subtype;
    wire::forward(e, w, ec);
    if (ec) {
        BOOST_TEST_EQ(out.size(), before);
    } else {
        BOOST_TEST(enc.end_document().has_value());
    }
    return out;
}

// The writer declares integer(negative, argument, subtype), so wire::forward
// passes it an integer event's subtype.
static_assert(requires(writer_type& w, wire::event const& e) {
    w.integer(e.negative, e.argument, e.subtype);
});

void generic_bridge() {
    using limits32 = std::numeric_limits<std::int32_t>;
    using limits64 = std::numeric_limits<std::int64_t>;
    auto const i64 = [](std::int64_t v) { return le(static_cast<std::uint64_t>(v), 8); };
    // Forwarding BSON to BSON through plain wire::forward keeps int32 and
    // int64 apart at every boundary, at the root and nested, so canonical
    // input copies exactly, as through adapters::forward.
    auto const widths = doc({
        elem(0x10, "a", i32(0)),
        elem(0x12, "b", i64(0)),
        elem(0x10, "c", i32(-1)),
        elem(0x12, "d", i64(-1)),
        elem(0x10, "e", i32(limits32::max())),
        elem(0x12, "f", i64(limits32::max())),
        elem(0x10, "g", i32(limits32::min())),
        elem(0x12, "h", i64(limits32::min())),
        elem(0x12, "i", i64(limits64::max())),
        elem(0x12, "j", i64(limits64::min())),
        elem(0x04, "k", doc({elem(0x12, "0", i64(7)), elem(0x10, "1", i32(7))})),
        elem(0x03, "l", doc({elem(0x12, "m", i64(-2)), elem(0x10, "n", i32(-2))})),
    });
    error_code ec;
    BOOST_TEST_EQ(to_hex(copy(widths, ec, true)), to_hex(widths));
    BOOST_TEST(!ec);
    error_code adapted;
    BOOST_TEST_EQ(to_hex(copy(widths, adapted)), to_hex(widths));
    BOOST_TEST(!adapted);
    // Every valid fixture copies exactly through plain wire::forward too.
    for (auto const& input : valid_fixtures()) {
        error_code copied;
        auto const out = copy(input, copied, true);
        BOOST_TEST(!copied);
        BOOST_TEST_EQ(to_hex(out), to_hex(input));
    }
    // One event at a time: the subtype decides the type; without a BSON type
    // byte (subtype 0, as from another format) the smallest type holds it.
    BOOST_TEST_EQ(to_hex(forwarded_integer(1, 0x12, ec)), to_hex(doc({elem(0x12, "k", i64(1))})));
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(to_hex(forwarded_integer(1, 0x10, ec)), to_hex(doc({elem(0x10, "k", i32(1))})));
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(to_hex(forwarded_integer(1, 0, ec)), to_hex(doc({elem(0x10, "k", i32(1))})));
    BOOST_TEST(!ec);
    auto const big = static_cast<std::int64_t>(std::uint64_t{1} << 40U);
    BOOST_TEST_EQ(to_hex(forwarded_integer(big, 0, ec)), to_hex(doc({elem(0x12, "k", i64(big))})));
    BOOST_TEST(!ec);
    // An int32 type byte on a value that needs int64 is refused, with the
    // writer's own code, and nothing is written for it.
    forwarded_integer(big, 0x10, ec);
    BOOST_TEST(ec == errc::unsupported_value);
}

}  // namespace

int main() {
    lossless();
    lossy();
    refused_scope();
    placement();
    type_bytes();
    generic_bridge();
    return boost::report_errors();
}
