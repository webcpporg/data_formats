// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Normative coverage of BSON 1.1: every element type, every framing rule and
// every malformation, each with its error and offset, through the parser,
// the cursor and the views alike.

#include "build.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/core/lightweight_test.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
using namespace webcpp::test;
using bson::errc;

/** All three readers reject the input with the same error and offset. */
void expect_error(bytes const& input, errc why, std::size_t offset,
                  bson::parse_options const& options = {}) {
    auto const p = via_parser(input, options);
    auto const c = via_cursor(input, options);
    auto const v = via_view(input, options);
    BOOST_TEST(!p.ok && !c.ok && !v.ok);
    BOOST_TEST(p.code == why);
    BOOST_TEST(c.code == why);
    BOOST_TEST(v.code == why);
    BOOST_TEST_EQ(p.offset, offset);
    BOOST_TEST_EQ(c.offset, offset);
    BOOST_TEST_EQ(v.offset, offset);
}

/** All three readers accept the input with the same trace. */
void expect_trace(bytes const& input, std::string const& trace,
                  bson::parse_options const& options = {}) {
    auto const p = via_parser(input, options);
    auto const c = via_cursor(input, options);
    auto const v = via_view(input, options);
    BOOST_TEST(p.ok);
    BOOST_TEST(c.ok);
    BOOST_TEST(v.ok);
    BOOST_TEST_EQ(p.trace, trace);
    BOOST_TEST_EQ(c.trace, trace);
    BOOST_TEST_EQ(v.trace, trace);
}

// The mission fixture {"a": int32(42)} and its exact native events.
void fixture_a42() {
    auto const input = hex("0c 00 00 00 10 61 00 2a 00 00 00 00");
    BOOST_TEST(input == doc({elem(0x10, "a", i32(42))}));
    expect_trace(input, R"({ k"a" i42 } )");
    error_code ec;
    bson::cursor c(input, ec);
    require(BOOST_TEST(!ec));
    auto e = c.current();
    BOOST_TEST(e.kind == bson::event_kind::document_begin);
    BOOST_TEST(e.type == bson::element_type::document);
    BOOST_TEST_EQ(e.offset, 0u);
    BOOST_TEST_EQ(e.length, 12u);
    BOOST_TEST_EQ(e.depth, 0u);
    c.next(ec);
    e = c.current();
    BOOST_TEST(e.kind == bson::event_kind::key);
    BOOST_TEST(e.type == bson::element_type::int32);
    BOOST_TEST_EQ(e.element, 4u);
    BOOST_TEST_EQ(e.offset, 5u);
    BOOST_TEST_EQ(e.text(), "a");
    BOOST_TEST_EQ(e.length, 1u);
    BOOST_TEST_EQ(e.depth, 1u);
    c.next(ec);
    e = c.current();
    BOOST_TEST(e.kind == bson::event_kind::scalar);
    BOOST_TEST_EQ(e.offset, 7u);
    BOOST_TEST_EQ(e.length, 4u);
    BOOST_TEST_EQ(e.int32(), 42);
    BOOST_TEST(e.data.data() == input.data() + 7);
    c.next(ec);
    e = c.current();
    BOOST_TEST(e.kind == bson::event_kind::document_end);
    BOOST_TEST_EQ(e.offset, 0u);
    BOOST_TEST_EQ(e.length, 12u);
    BOOST_TEST_EQ(e.value, 1u);
    c.next(ec);
    BOOST_TEST(!ec);
    BOOST_TEST(c.done());
}

// The malformed variants of the fixture (spec note section 9), with distinct errors.
void fixture_malformations() {
    // Length -1, 4 and an overrun: three distinct errors, all at offset 0.
    expect_error(hex("ffffffff 10 6100 2a000000 00"), errc::negative_length, 0);
    expect_error(hex("04000000 10 6100 2a000000 00"), errc::document_too_short, 0);
    expect_error(hex("0d000000 10 6100 2a000000 00"), errc::document_overrun, 0);
    // Length 13 with a 13th byte: the terminator at 11 comes before the end.
    expect_error(hex("0d000000 10 6100 2a000000 00 00"), errc::unexpected_terminator, 11);
    // Length 11: the int32 would end at 11, past the terminator at 10.
    expect_error(hex("0b000000 10 6100 2a000000 00"), errc::element_overrun, 7);
    expect_error(hex("0b000000 10 6100 2a000000"), errc::element_overrun, 7);
    expect_error(hex("0c000000 10 6100 2a000000 00 ff"), errc::trailing_data, 12);
    expect_error(hex("0c000000 10 6100 2a00"), errc::document_overrun, 0);
    expect_error(hex("0c000000 10 6100 2a000000 01"), errc::invalid_terminator, 11);
    expect_error(hex("0c000000 14 6100 2a000000 00"), errc::unknown_element_type, 4);
    expect_error(hex("0c000000 10 616161616161 00"), errc::unterminated_cstring, 5);
    expect_error(hex("ffffff7f 10 6100 2a000000 00"), errc::document_overrun, 0);
    expect_error(hex("00000080 10 6100 2a000000 00"), errc::negative_length, 0);
    // A child may never overrun its parent: checked before advancing into it.
    expect_error(hex("14000000 03 6100 0d000000 10 6100 2a000000 00 00"), errc::document_overrun,
                 7);
    expect_trace(hex("14000000 03 6100 0c000000 10 6100 2a000000 00 00"),
                 R"({ k"a" { k"a" i42 } } )");
    // An empty input and a length cut short.
    expect_error({}, errc::incomplete_document, 0);
    expect_error(hex("0500"), errc::incomplete_document, 0);
    expect_error(hex("05000000"), errc::document_overrun, 0);
    expect_error(cat({i32(5), byte1(0x7e)}), errc::invalid_terminator, 4);
    expect_error(cat({i32(8), byte1(0), raw("zz"), byte1(0)}), errc::unexpected_terminator, 4);
    expect_error(cat({i32(8), byte1(0x20), raw("zz"), byte1(0)}), errc::unknown_element_type, 4);
}

// Every element type of BSON 1.1 in one document, read by all three readers.
void every_type() {
    bytes const id = hex("0102030405060708090a0b0c");
    bytes const dec = hex("01000000000000000000000000004030");
    auto const input = doc({
        elem(0x01, "d", le(std::bit_cast<std::uint64_t>(1.5), 8)),
        elem(0x02, "s", str(std::string_view("a\0b\xc3\xa9", 5))),
        elem(0x03, "o", doc({elem(0x0a, "n", {})})),
        elem(0x04, "a", doc({elem(0x10, "0", i32(-1)), elem(0x08, "1", byte1(1))})),
        elem(0x05, "b", binary(0x80, hex("0102"))),
        elem(0x06, "u", {}),
        elem(0x07, "i", id),
        elem(0x08, "f", byte1(0)),
        elem(0x09, "t", le(static_cast<std::uint64_t>(-284643869501LL), 8)),
        elem(0x0a, "z", {}),
        elem(0x0b, "r", cat({cstr("^a.c$"), cstr("imx")})),
        elem(0x0c, "p", cat({str("db.coll"), id})),
        elem(0x0d, "j", str("f()")),
        elem(0x0e, "y", str("sym")),
        elem(0x0f, "w", code_with_scope("x+1", doc({elem(0x10, "x", i32(1))}))),
        elem(0x10, "n", i32(std::numeric_limits<std::int32_t>::min())),
        elem(0x11, "T", le((std::uint64_t{123456789} << 32U) | 42U, 8)),
        elem(0x12, "l",
             le(static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()), 8)),
        elem(0x13, "D", dec),
        elem(0xff, "m", {}),
        elem(0x7f, "M", {}),
    });
    std::string const trace =
        R"({ k"d" d000000000000f83f k"s" s"a\x00b\xc3\xa9" k"o" { k"n" null } )"
        R"(k"a" [ i-1 true ] k"b" x128:0102 k"u" undefined k"i" o0102030405060708090a0b0c )"
        R"(k"f" false k"t" t-284643869501 k"z" null k"r" r"^a.c$""imx" )"
        R"t(k"p" p"db.coll"0102030405060708090a0b0c k"j" j"f()" k"y" y"sym" )t"
        R"(k"w" ( c"x+1" { k"x" i1 } ) k"n" i-2147483648 k"T" T42,123456789 )"
        R"(k"l" l9223372036854775807 k"D" D01000000000000000000000000004030 )"
        R"(k"m" minkey k"M" maxkey } )";
    expect_trace(input, trace);

    // Typed access through the view.
    auto parsed = bson::parse_view(input);
    require(BOOST_TEST(parsed.has_value()));
    auto const root = parsed->root();
    BOOST_TEST_EQ(*root.at("d")->as_double(), 1.5);
    BOOST_TEST_EQ(*root.at("s")->as_string(), std::string_view("a\0b\xc3\xa9", 5));
    BOOST_TEST(root.at("o")->at("n")->is_null());
    BOOST_TEST_EQ(*root.at("a")->at(std::size_t{0})->as_int32(), -1);
    BOOST_TEST_EQ(*root.at("a")->at(std::size_t{1})->as_bool(), true);
    auto const b = *root.at("b")->as_binary();
    BOOST_TEST_EQ(b.subtype, 0x80);
    BOOST_TEST_EQ(to_hex(b.data), "0102");
    BOOST_TEST(root.at("u")->is_undefined());
    BOOST_TEST_EQ(to_hex(root.at("i")->as_object_id()->bytes), to_hex(id));
    BOOST_TEST_EQ(*root.at("f")->as_bool(), false);
    BOOST_TEST_EQ(*root.at("t")->as_datetime(), -284643869501LL);
    auto const r = *root.at("r")->as_regex();
    BOOST_TEST_EQ(r.pattern, "^a.c$");
    BOOST_TEST_EQ(r.options, "imx");
    auto p = *root.at("p")->as_db_pointer();
    BOOST_TEST_EQ(p.collection, "db.coll");
    BOOST_TEST_EQ(to_hex(p.id.bytes), to_hex(id));
    BOOST_TEST_EQ(*root.at("j")->as_javascript(), "f()");
    BOOST_TEST_EQ(*root.at("y")->as_symbol(), "sym");
    auto const w = *root.at("w")->as_code_with_scope();
    BOOST_TEST_EQ(w.code, "x+1");
    BOOST_TEST_EQ(*w.scope.at("x")->as_int32(), 1);
    BOOST_TEST_EQ(*root.at("n")->as_int32(), std::numeric_limits<std::int32_t>::min());
    auto const ts = *root.at("T")->as_timestamp();
    BOOST_TEST_EQ(ts.increment, 42u);
    BOOST_TEST_EQ(ts.seconds, 123456789u);
    BOOST_TEST_EQ(*root.at("l")->as_int64(), std::numeric_limits<std::int64_t>::max());
    auto const d = *root.at("D")->as_decimal128();
    BOOST_TEST_EQ(d.high(), 0x3040000000000000ULL);
    BOOST_TEST_EQ(d.low(), 1u);
    BOOST_TEST(root.at("m")->is_min_key());
    BOOST_TEST(root.at("M")->is_max_key());
    // Every type mismatch is reported, never converted.
    BOOST_TEST(root.at("n")->as_int64().error() == errc::type_mismatch);
    BOOST_TEST(root.at("d")->as_int32().error() == errc::type_mismatch);
    BOOST_TEST(root.at("s")->as_symbol().error() == errc::type_mismatch);
    BOOST_TEST(root.at("y")->as_string().error() == errc::type_mismatch);
    BOOST_TEST(root.at("missing").error() == errc::key_not_found);
    BOOST_TEST(root.at("a")->at(std::size_t{2}).error() == errc::index_out_of_range);
    BOOST_TEST(root.at(std::size_t{0}).error() == errc::type_mismatch);
}

// Double bits survive: negative zero, NaN payloads and infinities.
void double_bits() {
    for (std::uint64_t bits : {
             0x8000000000000000ULL,
             0x7ff8000000000012ULL,
             0x7ff0000000000000ULL,
             0xfff0000000000000ULL,
             0x7ff4000000000000ULL,
         }) {
        auto const input = doc({elem(0x01, "d", le(bits, 8))});
        error_code ec;
        bson::cursor c(input, ec);
        c.next(ec);
        c.next(ec);
        BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(c.current().number()), bits);
        auto const out = reencode(input, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(out == input);
    }
}

// Strings: S1 to S4, embedded zeroes, UTF-8 widths (spec note 4.2).
void strings() {
    expect_trace(doc({elem(0x02, "a", str(""))}), R"({ k"a" s"" } )");
    expect_trace(doc({elem(0x02, "a", str("\xe2\x98\x86"))}), R"({ k"a" s"\xe2\x98\x86" } )");
    expect_trace(doc({elem(0x02, "a", str(std::string_view("ab\0bab\0babab", 12)))}),
                 R"({ k"a" s"ab\x00bab\x00babab" } )");
    // Length 0 and -1, a length that takes the terminator, a length beyond
    // the document, a last byte other than 0x00, a 0x00 after an empty string
    // and a lone lead byte.
    expect_error(doc({elem(0x02, "q", i32(0))}), errc::invalid_string_length, 7);
    expect_error(doc({elem(0x02, "q", i32(-1))}), errc::negative_length, 7);
    expect_error(doc({elem(0x02, "q", cat({i32(4), raw("xyz")}))}), errc::element_overrun, 7);
    expect_error(doc({elem(0x02, "", cat({i32(0x00ffffff), raw("hello"), byte1(0)}))}),
                 errc::element_overrun, 6);
    expect_error(doc({elem(0x02, "q", cat({i32(4), raw("xyz\x01")}))}), errc::unterminated_string,
                 14);
    expect_error(doc({elem(0x02, "q", cat({str(""), byte1(0)}))}), errc::unexpected_terminator, 12);
    expect_error(doc({elem(0x02, "q", str("\xe9"))}), errc::invalid_utf8, 11);
    // Overlong, surrogate, beyond U+10FFFF, stray continuation, truncated.
    for (std::string_view const bad :
         {"\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\x80", "\xe2\x98"}) {
        expect_error(doc({elem(0x02, "a", str(bad))}), errc::invalid_utf8, 11);
        expect_error(doc({elem(0x0d, "a", str(bad))}), errc::invalid_utf8, 11);
        expect_error(doc({elem(0x0e, "a", str(bad))}), errc::invalid_utf8, 11);
    }
    // A bad sequence after valid text is located at its first byte.
    expect_error(doc({elem(0x02, "a", str("ok\xe9"))}), errc::invalid_utf8, 13);
}

// Keys are cstrings: bounded by the terminator, no embedded 0x00, UTF-8.
void keys() {
    expect_trace(doc({elem(0x0a, "", {}), elem(0x0a, "$a.b", {})}),
                 R"({ k"" null k"$a.b" null } )");
    // Repeated names are preserved in order.
    expect_trace(doc({elem(0x10, "x", i32(1)), elem(0x10, "x", i32(2))}),
                 R"({ k"x" i1 k"x" i2 } )");
    expect_error(doc({elem(0x0a, "\xff", {})}), errc::invalid_utf8, 5);
    expect_error(doc({elem(0x0a, "a\xc3", {})}), errc::invalid_utf8, 6);
    // A key written with an embedded zero leaves a 0x00 type byte early.
    // Key "k\0": the int32 is read one byte early and its last byte is 0x00.
    expect_error(cat({i32(13), byte1(0x10), raw("k"), byte1(0), byte1(0), i32(1), byte1(0)}),
                 errc::unexpected_terminator, 11);
}

// Arrays: keys "0", "1", ... in strict mode; any keys with the accept policy.
void arrays() {
    expect_trace(doc({elem(0x04, "a", doc({}))}), R"({ k"a" [ ] } )");
    auto const ten = [] {
        bytes body;
        for (int i = 0; i < 11; ++i) {
            auto const e = elem(0x10, std::to_string(i), i32(i));
            body.insert(body.end(), e.begin(), e.end());
        }
        return cat({i32(static_cast<std::int64_t>(body.size()) + 5), body, byte1(0)});
    }();
    expect_trace(doc({elem(0x04, "a", ten)}), R"({ k"a" [ i0 i1 i2 i3 i4 i5 i6 i7 i8 i9 i10 ] } )");
    bson::parse_options lenient;
    lenient.array_keys = bson::array_key_policy::accept;
    for (auto const& keys : {
             std::vector<std::string_view>{"", "1"},
             {"0", "0"},
             {"a", "b"},
             {"1", "0"},
             {"00", "1"},
         }) {
        auto const input = doc(
            {elem(0x04, "a", doc({elem(0x10, keys[0], i32(10)), elem(0x10, keys[1], i32(20))}))});
        // The first key is checked at 12; a correct "0" moves the check to 19.
        expect_error(input, errc::invalid_array_key, keys[0] == "0" ? 19 : 12);
        expect_trace(input, R"({ k"a" [ i10 i20 ] } )", lenient);
        error_code ec;
        auto const canonical = reencode(input, ec, lenient);
        BOOST_TEST(!ec);
        BOOST_TEST(
            canonical ==
            doc({elem(0x04, "a", doc({elem(0x10, "0", i32(10)), elem(0x10, "1", i32(20))}))}));
    }
    // Strict keys still need their terminator, before the array's end.
    expect_error(hex("0e000000 04 6100 06000000 0a 30 00"), errc::unterminated_cstring, 12);
    // An array that takes its parent's terminator; one a byte short, whose
    // declared last byte is 0x00 by accident (only the value bound catches
    // it); a string that takes the array's terminator.
    expect_error(doc({elem(0x04, "v", cat({i32(13), elem(0x10, "0", i32(7)), byte1(0)}))}),
                 errc::document_overrun, 7);
    expect_error(doc({elem(0x04, "v", cat({i32(11), elem(0x10, "0", i32(7)), byte1(0)}))}),
                 errc::element_overrun, 14);
    expect_error(
        doc({
            elem(0x04, "bar",
                 cat({i32(16), byte1(2), cstr("0"), i32(5), raw("qux"), byte1(0), byte1(0)})),
        }),
        errc::element_overrun, 16);
}

// Binary: subtypes, zero length, the old subtype 0x02 and its inner length.
void binaries() {
    expect_trace(doc({elem(0x05, "x", binary(0, {}))}), R"({ k"x" x0: } )");
    for (unsigned const subtype :
         {0u, 1u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 0x0au, 0x7fu, 0x80u, 0xffu}) {
        auto const input = doc({elem(0x05, "x", binary(subtype, hex("deadbeef")))});
        expect_trace(input, R"({ k"x" x)" + std::to_string(subtype) + R"(:deadbeef } )");
    }
    // Subtype 0x02 holds an inner length; the value is the inner payload.
    auto const old_binary = [](std::int64_t inner) {
        return doc({elem(0x05, "z", cat({i32(6), byte1(2), i32(inner), hex("1234")}))});
    };
    auto const old = old_binary(2);
    expect_trace(old, R"({ k"z" x2:1234 } )");
    error_code ec;
    BOOST_TEST(reencode(old, ec) == old);
    for (std::int64_t inner : {3, 1, -1, 6}) {
        expect_error(old_binary(inner), errc::invalid_old_binary_length, 12);
    }
    expect_error(doc({elem(0x05, "x", cat({i32(3), byte1(2), hex("aabbcc")}))}),
                 errc::invalid_old_binary_length, 12);
    expect_error(doc({elem(0x05, "z", cat({i32(-1), byte1(0)}))}), errc::negative_length, 7);
    expect_error(
        doc({elem(0x05, "z", cat({i32(255), byte1(5), hex("00112233445566778899aabbccddeeff")}))}),
        errc::element_overrun, 7);
}

// Booleans are exactly 0x00 or 0x01.
void booleans() {
    expect_trace(doc({elem(0x08, "t", byte1(1))}), R"({ k"t" true } )");
    expect_trace(doc({elem(0x08, "t", byte1(0))}), R"({ k"t" false } )");
    for (unsigned const b : {0x03u, 0x80u}) {
        expect_error(doc({elem(0x08, "t", byte1(b))}), errc::invalid_boolean, 7);
    }
}

// Fixed-width values must end before the terminator.
void fixed_widths() {
    // Each declares a length that ends the payload early.
    expect_error(cat({i32(12), byte1(0x09), cstr("t"), hex("01020304"), byte1(0)}),
                 errc::element_overrun, 7);
    expect_error(cat({i32(9), byte1(0x10), cstr("i"), hex("0700"), byte1(0)}),
                 errc::element_overrun, 7);
    expect_error(cat({i32(12), byte1(0x12), cstr("l"), hex("0a0b0c0d"), byte1(0)}),
                 errc::element_overrun, 7);
    expect_error(cat({i32(15), byte1(0x11), cstr("s"), hex("01000000020000"), byte1(0)}),
                 errc::element_overrun, 7);
    expect_error(cat({i32(11), byte1(0x01), cstr("f"), hex("0000e03f"), byte1(0)}),
                 errc::element_overrun, 7);
    // The input ends inside an ObjectId: the root declares more than exists.
    expect_error(cat({i32(18), byte1(0x07), cstr("o"), hex("0102030405060708090a")}),
                 errc::document_overrun, 0);
    expect_error(hex("17000000 13 6400 00000000000000000000000000000000"), errc::element_overrun,
                 7);
}

// Regex: two cstrings; option order preserved, or required sorted by policy.
void regexes() {
    expect_trace(doc({elem(0x0b, "r", cat({cstr(""), cstr("")}))}), R"({ k"r" r"""" } )");
    auto const unsorted = doc({elem(0x0b, "a", cat({cstr("abc"), cstr("mix")}))});
    expect_trace(unsorted, R"({ k"a" r"abc""mix" } )");
    bson::parse_options sorted;
    sorted.regex_options = bson::regex_option_policy::sorted;
    expect_error(unsorted, errc::unsorted_regex_options, 11, sorted);
    expect_error(doc({elem(0x0b, "a", cat({cstr("abc"), cstr("ii")}))}),
                 errc::unsorted_regex_options, 11, sorted);
    expect_trace(doc({elem(0x0b, "a", cat({cstr("abc"), cstr("imsux")}))}),
                 R"({ k"a" r"abc""imsux" } )", sorted);
    // A 0x00 inside the pattern or the options shows up as a bad type byte.
    expect_error(
        cat({i32(15), byte1(0x0b), cstr("r"), cstr("x"), cstr("y"), raw("im"), byte1(0), byte1(0)}),
        errc::unknown_element_type, 11);
    expect_error(
        cat({i32(16), byte1(0x0b), cstr("r"), cstr("xyz"), cstr("s"), cstr("x"), byte1(0)}),
        errc::unknown_element_type, 13);
    // Both cstrings end before the terminator.
    expect_error(hex("0a000000 0b 6100 6162 00"), errc::unterminated_cstring, 7);
    expect_error(hex("0b000000 0b 6100 6100 69 00"), errc::unterminated_cstring, 9);
    expect_error(doc({elem(0x0b, "a", cat({cstr("\xff"), cstr("")}))}), errc::invalid_utf8, 7);
    expect_error(doc({elem(0x0b, "a", cat({cstr(""), cstr("\xc3")}))}), errc::invalid_utf8, 8);
}

// DBPointer (deprecated): a namespace string and 12 bytes.
void db_pointers() {
    bytes const id = hex("0102030405060708090a0b0c");
    auto const pointer = [](bytes const& payload) { return doc({elem(0x0c, "p", payload)}); };
    expect_trace(pointer(cat({str("n"), id})), R"({ k"p" p"n"0102030405060708090a0b0c } )");
    expect_error(pointer(cat({i32(-1), cstr("n"), id})), errc::negative_length, 7);
    expect_error(pointer(cat({i32(0), cstr("n"), id})), errc::invalid_string_length, 7);
    expect_error(pointer(cat({i32(2), raw("nn"), id})), errc::unterminated_string, 12);
    // An ObjectId of 7 and of 11 bytes: the namespace bound includes the 12 bytes.
    expect_error(pointer(cat({str("xy"), hex("01020304050607")})), errc::element_overrun, 7);
    expect_error(pointer(cat({str("xy"), hex("0102030405060708090a0b")})), errc::element_overrun,
                 7);
    expect_error(pointer(cat({str("\xe9"), id})), errc::invalid_utf8, 11);
}

// Code with scope: total length consistency C1 to C5 (spec note 4.15).
void code_with_scope_rules() {
    expect_trace(doc({elem(0x0f, "w", code_with_scope("", doc({})))}), R"({ k"w" ( c"" { } ) } )");
    // A 40-byte document: total 32 = 4 + str("efgh") 9 + a 19-byte scope.
    auto const scope = doc({elem(0x10, "m", i32(2)), elem(0x10, "n", i32(3))});
    auto const t = [&](std::int64_t total) {
        return cat({i32(40), byte1(0x0f), cstr("w"), i32(total), str("efgh"), scope, byte1(0)});
    };
    expect_trace(t(32), R"({ k"w" ( c"efgh" { k"m" i2 k"n" i3 } ) } )");
    expect_error(t(0), errc::invalid_code_with_scope_length, 7);
    expect_error(t(-1), errc::negative_length, 7);
    expect_error(cat({i32(22), byte1(0x0f), cstr("w"), i32(13), str(""), doc({}), byte1(0)}),
                 errc::invalid_code_with_scope_length, 7);
    expect_error(t(31), errc::document_overrun, 20);
    expect_error(t(33), errc::element_overrun, 7);
    expect_error(t(255), errc::element_overrun, 7);
    auto const s = [&](std::int64_t length) {
        return cat({
            i32(40),
            byte1(0x0f),
            cstr("w"),
            i32(32),
            i32(length),
            raw("efgh"),
            byte1(0),
            scope,
            byte1(0),
        });
    };
    expect_error(s(4), errc::unterminated_string, 18);
    expect_error(s(6), errc::unterminated_string, 20);
    expect_error(s(-1), errc::negative_length, 11);
    expect_error(s(255), errc::element_overrun, 11);
    // The scope is validated like any document: here its string has length 0.
    expect_error(cat({
                     i32(29),
                     byte1(0x0f),
                     cstr("c"),
                     i32(21),
                     str(""),
                     cat({i32(12), byte1(2), cstr(""), i32(0), byte1(0), byte1(0)}),
                     byte1(0),
                 }),
                 errc::invalid_string_length, 22);
    // A scope that ends before the declared total.
    auto const short_scope =
        cat({hex("17000000 0F 6100"), i32(15), str(""), doc({}), byte1(0), byte1(0)});
    expect_error(short_scope, errc::invalid_code_with_scope_length, 7);
    // A code that leaves no room for the scope's length.
    auto const no_room = cat({hex("16000000 0F 6100"), i32(14), str("abcde"), byte1(0)});
    expect_error(no_room, errc::invalid_code_with_scope_length, 7);
}

// Embedded documents.
void documents() {
    expect_trace(doc({elem(0x03, "e", doc({}))}), R"({ k"e" { } } )");
    // A child that takes its parent's terminator.
    expect_error(
        doc({elem(0x03, "qux", cat({i32(15), elem(0x10, "baz", i32(0x7fffffff)), byte1(0)}))}),
        errc::document_overrun, 9);
    // The boolean would occupy the inner terminator: a value overrun, found first.
    expect_error(
        doc({elem(0x03, "qux", cat({i32(10), byte1(8), cstr("zap"), byte1(1), byte1(0)}))}),
        errc::element_overrun, 18);
    expect_error(
        doc({
            elem(0x03, "qux",
                 cat({i32(18), byte1(2), cstr("zap"), i32(5), raw("abc"), byte1(0), byte1(0)})),
        }),
        errc::element_overrun, 18);
    // An inner key written as "b\0".
    expect_error(cat({
                     i32(21),
                     byte1(3),
                     cstr("y"),
                     cat({i32(13), byte1(0x10), raw("b"), byte1(0), byte1(0), i32(1), byte1(0)}),
                     byte1(0),
                 }),
                 errc::unexpected_terminator, 18);
    expect_error(doc({elem(0x03, "a", hex("04000000 00"))}), errc::document_too_short, 7);
    expect_error(doc({elem(0x03, "a", hex("ffffffff 00"))}), errc::negative_length, 7);
    expect_error(hex("0a000000 03 6100 0500 00"), errc::element_overrun, 7);
}

// Limits are policies, separate from format rules, each with its own error.
void limits() {
    auto const input = doc({
        elem(0x02, "key", str("abcd")),
        elem(0x05, "b", binary(0, hex("0102"))),
        elem(0x04, "a", doc({elem(0x0a, "0", {}), elem(0x0a, "1", {})})),
    });
    expect_trace(input, R"({ k"key" s"abcd" k"b" x0:0102 k"a" [ null null ] } )");
    bson::parse_options o;
    o.limits.max_document_size = input.size() - 1;
    expect_error(input, errc::document_too_large, 0, o);
    o = {};
    o.limits.max_key_size = 2;
    expect_error(input, errc::size_limit_exceeded, 5, o);
    o = {};
    o.limits.max_string_size = 3;
    expect_error(input, errc::size_limit_exceeded, 9, o);
    o = {};
    o.limits.max_binary_size = 1;
    expect_error(input, errc::size_limit_exceeded, 21, o);
    o = {};
    o.limits.max_elements = 2;
    expect_error(input, errc::element_limit_exceeded, 28, o);
    o = {};
    o.limits.max_total_elements = 4;
    expect_error(input, errc::element_limit_exceeded, 38, o);
    o = {};
    o.limits.max_depth = 1;
    expect_error(input, errc::depth_limit_exceeded, 31, o);
    o.limits.max_depth = 0;
    expect_error(input, errc::depth_limit_exceeded, 0, o);
    // The MongoDB 16 MiB server limit is an opt-in policy value.
    BOOST_TEST_EQ(bson::mongodb_max_document_size, 16u * 1024 * 1024);
    BOOST_TEST_EQ(bson::limits{}.max_document_size, bson::format_max_size);
}

/** n nested documents under key "a", innermost empty: level k starts at 7k. */
bytes nested(std::size_t n) {
    bytes out;
    for (std::size_t k = 0; k <= n; ++k) {
        auto const length =
            i32(5 + (8 * (static_cast<std::int64_t>(n) - static_cast<std::int64_t>(k))));
        out.insert(out.end(), length.begin(), length.end());
        if (k != n) {
            for (auto b : {0x03, 0x61, 0x00}) {
                out.push_back(static_cast<std::byte>(b));
            }
        }
    }
    out.insert(out.end(), n + 1, std::byte{0});
    return out;
}

// Depth is an explicit stack: deep documents never recurse, and the limit holds.
void depth() {
    auto const deep = nested(127);
    BOOST_TEST(via_cursor(deep).ok);
    BOOST_TEST(via_view(deep).ok);
    BOOST_TEST(via_parser(deep).ok);
    auto const deeper = nested(128);
    std::size_t const offset = std::size_t{128} * 7;
    expect_error(deeper, errc::depth_limit_exceeded, offset);
    bson::parse_options o;
    o.limits.max_depth = 100000;
    auto const bomb = nested(20000);
    auto const cursor = via_cursor(bomb, o);
    BOOST_TEST(cursor.ok);
    BOOST_TEST_EQ(via_parser(bomb, o).trace, cursor.trace);
    BOOST_TEST_EQ(via_view(bomb, o).trace, cursor.trace);
    auto indexed = bson::parse_view(bomb, o);
    require(BOOST_TEST(indexed.has_value()));
    BOOST_TEST_EQ(indexed->record_count(), 20001u);
}

// Every type byte outside the specification is an error; none can be skipped.
void unknown_types() {
    for (unsigned t = 0x14; t < 0x100; ++t) {
        if (t == 0x7f || t == 0xff) {
            continue;
        }
        expect_error(doc({elem(t, "a", {})}), errc::unknown_element_type, 4);
    }
}

}  // namespace

int main() {
    fixture_a42();
    fixture_malformations();
    every_type();
    double_bits();
    strings();
    keys();
    arrays();
    binaries();
    booleans();
    fixed_widths();
    regexes();
    db_pointers();
    code_with_scope_rules();
    documents();
    limits();
    depth();
    unknown_types();
    return boost::report_errors();
}
