// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The Wire binding: the shared file_entry and manifest through decode_into,
// parse_view with project, the streaming typed parser, the generic cursor
// path and serialize, with exact bytes; closed records, integer ranges, the
// text and bytes distinction, native leaves, and Boost.Container and
// Boost.MultiIndex destinations whose refusals are reported.

#include <webcpp/data_formats/bson/codecs.hpp>
#include "../support/result.hpp"

#include "build.hpp"
#include "model.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/ordered_index.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
namespace mi = boost::multi_index;
using namespace webcpp::test;
using bson::errc;

namespace {

namespace shapes {

/** The mission fixture as a record. */
struct answer {
    std::int32_t a{};
    bool operator==(answer const&) const = default;
};
BOOST_DESCRIBE_STRUCT(answer, (), (a))

/** Every integer width and signedness. */
struct integers {
    std::int8_t i8{};
    std::int16_t i16{};
    std::int32_t i32{};
    std::int64_t i64{};
    std::uint8_t u8{};
    std::uint16_t u16{};
    std::uint32_t u32{};
    std::uint64_t u64{};
    bool operator==(integers const&) const = default;
};
BOOST_DESCRIBE_STRUCT(integers, (), (i8, i16, i32, i64, u8, u16, u32, u64))

/** A narrow destination for range checks. */
struct narrow {
    std::uint8_t value{};
    bool operator==(narrow const&) const = default;
};
BOOST_DESCRIBE_STRUCT(narrow, (), (value))

/** A wide unsigned destination. */
struct wide {
    std::uint64_t value{};
    bool operator==(wide const&) const = default;
};
BOOST_DESCRIBE_STRUCT(wide, (), (value))

/** Text, bytes, a double and a boolean. */
struct mixed {
    std::string text;
    std::vector<std::byte> blob;
    double number{};
    bool flag{};

    bool operator==(mixed const& o) const {
        return text == o.text && blob == o.blob && flag == o.flag &&
               std::bit_cast<std::uint64_t>(number) == std::bit_cast<std::uint64_t>(o.number);
    }
};
BOOST_DESCRIBE_STRUCT(mixed, (), (text, blob, number, flag))

/** The BSON types without a generic model. */
struct natives {
    bson::object_id id;
    bson::decimal128 amount;
    bson::timestamp stamp;
    bson::utc_datetime when;
    bool operator==(natives const&) const = default;
};
BOOST_DESCRIBE_STRUCT(natives, (), (id, amount, stamp, when))

/** A record with no field: an empty document. */
struct nothing {
    bool operator==(nothing const&) const = default;
};
BOOST_DESCRIBE_STRUCT(nothing, (), ())

/** A record renamed for BSON only. */
struct renamed {
    std::int32_t identifier{};
    bool operator==(renamed const&) const = default;
};
BOOST_DESCRIBE_STRUCT(renamed, (), (identifier))

/** Nested sequences. */
struct grid {
    std::vector<std::vector<std::int32_t>> rows;
    bool operator==(grid const&) const = default;
};
BOOST_DESCRIBE_STRUCT(grid, (), (rows))

/** Boost.Container vector of entries. */
struct listing {
    boost::container::vector<model::file_entry> files;
    bool operator==(listing const&) const = default;
};
BOOST_DESCRIBE_STRUCT(listing, (), (files))

/** Entries in arrival order with unique names. */
using unique_files = mi::multi_index_container<
    model::file_entry,
    mi::indexed_by<mi::sequenced<>, mi::ordered_unique<mi::member<model::file_entry, std::string,
                                                                  &model::file_entry::name>>>>;

/** Boost.MultiIndex destination. */
struct catalog {
    unique_files files;
    bool operator==(catalog const&) const = default;
};
BOOST_DESCRIBE_STRUCT(catalog, (), (files))

}  // namespace shapes

}  // namespace

template <>
inline constexpr std::string_view
    webcpp::data_formats::bson::adapters::field_name<&shapes::renamed::identifier> = "_id";

namespace {

using counts = std::map<std::string, std::int64_t>;

/** Read a document with every typed path and check they agree. */
template <class T>
error_code read_all(bytes const& input, T& out, wire::project_options mapping = {}) {
    error_code direct;
    T a{};
    direct = webcpp::codecs::decode_into(bson::format{.mapping = mapping}, input, a).error();

    error_code projected;
    T b{};
    auto doc = bson::parse_view(input);
    if (!doc) {
        projected = doc.error().code;
    } else {
        bson::adapters::project(doc->root(), b, projected, mapping);
    }

    error_code generic;
    T c{};
    {
        bson::wire_cursor in(input, generic);
        if (!generic) {
            bson::adapters::typed_reader<T> reader(c, mapping);
            wire::drive(in, reader, generic);
            if (!generic && !reader.done()) {
                generic = errc::incomplete_document;
            }
        }
    }

    // One byte at a time through the streaming typed parser.
    error_code streamed;
    T d{};
    {
        bson::parser_for<T> p({}, &d, mapping);
        for (std::size_t i = 0; i < input.size() && !streamed; ++i) {
            p.write_some(i + 1 != input.size(), bson::byte_view(input).subspan(i, 1), streamed);
        }
        if (!streamed && !p.handler().done()) {
            streamed = errc::incomplete_document;
        }
    }

    BOOST_TEST(direct == projected);
    BOOST_TEST(direct == generic);
    BOOST_TEST(direct == streamed);
    if (!direct) {
        BOOST_TEST(a == b);
        BOOST_TEST(a == c);
        BOOST_TEST(a == d);
        out = std::move(a);
    }
    return direct;
}

/** Serialize, compare with the push encoder, and read back every way. */
template <class T>
void round_trip(T const& value, bytes const& expected,
                bson::serialize_options const& options = {}) {
    error_code ec;
    auto const out = test_support::take(webcpp::codecs::encode(
                                            bson::format{
                                                .limits = options.limits,
                                                .maps = options.maps,
                                                .resource = options.resource,
                                            },
                                            value),
                                        ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(to_hex(out), to_hex(expected));
    bytes pushed;
    bson::append_sink<bytes> sink(pushed);
    bson::encoder<bson::append_sink<bytes>> e(sink, bson::encode_options{options.limits});
    BOOST_TEST(bson::adapters::write(e, value, options.maps).has_value());
    BOOST_TEST(e.done());
    BOOST_TEST_EQ(to_hex(pushed), to_hex(expected));
    T back{};
    BOOST_TEST(!read_all(expected, back));
    BOOST_TEST(back == value);
}

bytes entry(std::string_view name, std::uint64_t length) {
    return doc({elem(0x02, "name", str(name)), elem(0x12, "length", le(length, 8))});
}

void file_entry_bytes() {
    model::file_entry const value{.name = "demo", .size = 42};
    auto const expected = entry("demo", 42);
    BOOST_TEST_EQ(to_hex(expected),
                  "24000000026e616d65000500000064656d6f00126c656e677468002a0000000000000000");
    round_trip(value, expected);
    // Fields are matched by name in any order on input.
    auto const reversed = doc({elem(0x12, "length", le(42, 8)), elem(0x02, "name", str("demo"))});
    model::file_entry back{};
    BOOST_TEST(!read_all(reversed, back));
    BOOST_TEST(back == value);
    // An int32 length reads into the uint64 field exactly.
    auto const narrow_length =
        doc({elem(0x02, "name", str("demo")), elem(0x10, "length", i32(42))});
    BOOST_TEST(!read_all(narrow_length, back));
    BOOST_TEST(back == value);
}

void mission_fixture() {
    round_trip(shapes::answer{42}, hex("0c 00 00 00 10 61 00 2a 00 00 00 00"));
}

void manifest_bytes() {
    model::manifest const value{
        .files = {{.name = "a.bin", .size = 1}, {.name = "b.bin", .size = 2}},
        .tags = {{"team", "qa"}, {"env", "dev"}},
    };
    auto const files =
        doc({elem(0x03, "0", entry("a.bin", 1)), elem(0x03, "1", entry("b.bin", 2))});
    // The deterministic profile orders map keys as unsigned bytes.
    auto const expected = doc({
        elem(0x04, "files", files),
        elem(0x03, "tags", doc({elem(0x02, "env", str("dev")), elem(0x02, "team", str("qa"))})),
    });
    round_trip(value, expected, {.maps = bson::map_order::bytewise});
    // Iteration order is the default: the bytes follow the map's own order.
    error_code ec;
    auto const iterated = test_support::take(webcpp::codecs::encode(bson::format(), value), ec);
    BOOST_TEST(!ec);
    model::manifest back;
    BOOST_TEST(!read_all(iterated, back));
    BOOST_TEST(back == value);
    BOOST_TEST_EQ(iterated.size(), expected.size());
    // Empty collections are an empty array and an empty document.
    round_trip(model::manifest(), doc({elem(0x04, "files", doc({})), elem(0x03, "tags", doc({}))}));
}

void closed_records() {
    model::file_entry out{.name = "keep", .size = 7};
    auto const extra = doc({
        elem(0x02, "name", str("x")),
        elem(0x12, "length", le(1, 8)),
        elem(0x04, "more", doc({elem(0x10, "0", i32(1))})),
    });
    BOOST_TEST(read_all(extra, out) == errc::unknown_field);
    BOOST_TEST(out == (model::file_entry{"keep", 7}));
    BOOST_TEST(!read_all(extra, out, {.unknown = wire::unknown_keys::ignore}));
    BOOST_TEST(out == (model::file_entry{"x", 1}));
    BOOST_TEST(read_all(doc({elem(0x02, "name", str("x"))}), out) == errc::missing_field);
    BOOST_TEST(read_all(doc({elem(0x02, "name", str("x")), elem(0x12, "length", le(1, 8)),
                             elem(0x02, "name", str("y"))}),
                        out) == errc::duplicate_key);
    // A record is a document, nothing else.
    shapes::grid g;
    BOOST_TEST(read_all(doc({elem(0x03, "rows", doc({}))}), g) == errc::type_mismatch);
    // An ignored unknown value of any type is skipped whole.
    auto const exotic = doc({
        elem(0x0f, "w", code_with_scope("f", doc({elem(0x10, "x", i32(1))}))),
        elem(0x0b, "r", cat({cstr("a"), cstr("i")})),
        elem(0x0c, "p", cat({str("n"), hex("0102030405060708090a0b0c")})),
        elem(0x02, "name", str("z")),
        elem(0x12, "length", le(5, 8)),
    });
    BOOST_TEST(!read_all(exotic, out, {.unknown = wire::unknown_keys::ignore}));
    BOOST_TEST(out == (model::file_entry{"z", 5}));
    BOOST_TEST(read_all(exotic, out) == errc::unknown_field);
    // Malformed input is reported as malformed even after the destination
    // refused an earlier key: the int32 here would overrun its document.
    auto const malformed = hex("08000000 10 6100 2a000000 00");
    error_code ec;
    ec = webcpp::codecs::decode_into(bson::format(), malformed, out).error();
    BOOST_TEST(ec == errc::element_overrun);
    BOOST_TEST(bson::parse_view(malformed).error().code == errc::element_overrun);
    // A streaming parser cannot look ahead: it stops at the first refusal.
    bson::parser_for<model::file_entry> streaming(bson::parse_options(), &out);
    streaming.write_some(false, malformed, ec);
    BOOST_TEST(ec == errc::unknown_field);
    // Empty records are empty documents.
    round_trip(shapes::nothing{}, doc({}));
    // A BSON-only name override wins.
    round_trip(shapes::renamed{9}, doc({elem(0x10, "_id", i32(9))}));
}

void integers() {
    shapes::integers const value{
        .i8 = -8,
        .i16 = -16,
        .i32 = -32,
        .i64 = -64,
        .u8 = 8,
        .u16 = 16,
        .u32 = 32,
        .u64 = 64,
    };
    auto const expected = doc({
        elem(0x10, "i8", i32(-8)),
        elem(0x10, "i16", i32(-16)),
        elem(0x10, "i32", i32(-32)),
        elem(0x12, "i64", le(static_cast<std::uint64_t>(-64), 8)),
        elem(0x12, "u8", le(8, 8)),
        elem(0x12, "u16", le(16, 8)),
        elem(0x12, "u32", le(32, 8)),
        elem(0x12, "u64", le(64, 8)),
    });
    round_trip(value, expected);
    shapes::integers const extremes{
        .i8 = std::numeric_limits<std::int8_t>::min(),
        .i16 = std::numeric_limits<std::int16_t>::min(),
        .i32 = std::numeric_limits<std::int32_t>::min(),
        .i64 = std::numeric_limits<std::int64_t>::min(),
        .u8 = std::numeric_limits<std::uint8_t>::max(),
        .u16 = std::numeric_limits<std::uint16_t>::max(),
        .u32 = std::numeric_limits<std::uint32_t>::max(),
        .u64 = std::uint64_t{0x7fffffffffffffff},
    };
    error_code ec;
    auto const bytes_out = test_support::take(webcpp::codecs::encode(bson::format(), extremes), ec);
    BOOST_TEST(!ec);
    shapes::integers back{};
    BOOST_TEST(!read_all(bytes_out, back));
    BOOST_TEST(back == extremes);
    // uint64 above the int64 maximum has no BSON integer: refused, never wrapped.
    auto const too_big = test_support::take(
        webcpp::codecs::encode(bson::format(), shapes::wide{std::uint64_t{1} << 63U}), ec);
    BOOST_TEST(ec == errc::unsupported_value);
    BOOST_TEST(too_big.empty());
    // Reading is exact and range checked.
    shapes::narrow n{};
    BOOST_TEST(!read_all(doc({elem(0x12, "value", le(255, 8))}), n));
    BOOST_TEST_EQ(n.value, 255);
    BOOST_TEST(read_all(doc({elem(0x10, "value", i32(256))}), n) == errc::integer_overflow);
    BOOST_TEST(read_all(doc({elem(0x10, "value", i32(-1))}), n) == errc::integer_overflow);
    shapes::wide w{};
    BOOST_TEST(read_all(doc({elem(0x12, "value", le(static_cast<std::uint64_t>(-1), 8))}), w) ==
               errc::integer_overflow);
    // Nothing converts between numbers of different kinds.
    BOOST_TEST(read_all(doc({elem(0x01, "value", le(std::bit_cast<std::uint64_t>(1.0), 8))}), n) ==
               errc::type_mismatch);
    BOOST_TEST(read_all(doc({elem(0x09, "value", le(1, 8))}), n) == errc::type_mismatch);
    BOOST_TEST(read_all(doc({elem(0x08, "value", byte1(1))}), n) == errc::type_mismatch);
}

void text_and_bytes() {
    shapes::mixed const value{
        .text = std::string("a\0\xc3\xa9", 4),
        .blob = {std::byte{0}, std::byte{0xff}},
        .number = -0.0,
        .flag = true,
    };
    auto const expected = doc({
        elem(0x02, "text", str(std::string_view("a\0\xc3\xa9", 4))),
        elem(0x05, "blob", binary(0, hex("00ff"))),
        elem(0x01, "number", le(0x8000000000000000ULL, 8)),
        elem(0x08, "flag", byte1(1)),
    });
    round_trip(value, expected);
    // NaN payloads survive the typed path.
    shapes::mixed nan = value;
    nan.number = std::bit_cast<double>(0x7ff8000000000012ULL);
    error_code ec;
    auto const nan_bytes = test_support::take(webcpp::codecs::encode(bson::format(), nan), ec);
    shapes::mixed nan_back;
    BOOST_TEST(!read_all(nan_bytes, nan_back));
    BOOST_TEST(nan_back == nan);
    // Text is never bytes and bytes are never text.
    auto const swapped = doc({
        elem(0x05, "text", binary(0, hex("61"))),
        elem(0x05, "blob", binary(0, {})),
        elem(0x01, "number", le(0, 8)),
        elem(0x08, "flag", byte1(0)),
    });
    shapes::mixed out;
    BOOST_TEST(read_all(swapped, out) == errc::type_mismatch);
    auto const text_blob = doc({
        elem(0x02, "text", str("a")),
        elem(0x02, "blob", str("b")),
        elem(0x01, "number", le(0, 8)),
        elem(0x08, "flag", byte1(0)),
    });
    BOOST_TEST(read_all(text_blob, out) == errc::type_mismatch);
    // Only subtype 0x00 is generic bytes.
    auto const uuid = doc({
        elem(0x02, "text", str("a")),
        elem(0x05, "blob", binary(4, hex("aa"))),
        elem(0x01, "number", le(0, 8)),
        elem(0x08, "flag", byte1(0)),
    });
    BOOST_TEST(read_all(uuid, out) == errc::type_mismatch);
    // Symbols and JavaScript are not strings.
    auto const symbol = doc({
        elem(0x0e, "text", str("a")),
        elem(0x05, "blob", binary(0, {})),
        elem(0x01, "number", le(0, 8)),
        elem(0x08, "flag", byte1(0)),
    });
    BOOST_TEST(read_all(symbol, out) == errc::type_mismatch);
    // Output text must be UTF-8.
    shapes::mixed bad = value;
    bad.text = "\xff";
    BOOST_TEST(test_support::take(webcpp::codecs::encode(bson::format(), bad), ec).empty());
    BOOST_TEST(ec == errc::invalid_utf8);
}

void native_leaves() {
    shapes::natives value;
    for (std::size_t i = 0; i < 12; ++i) {
        value.id.bytes[i] = static_cast<std::byte>(i + 1);
    }
    value.amount.bytes[0] = std::byte{1};
    value.amount.bytes[15] = std::byte{0x30};
    value.amount.bytes[14] = std::byte{0x40};
    value.stamp = {.increment = 7, .seconds = 1700000000};
    value.when = {-284643869501};
    auto const expected = doc({
        elem(0x07, "id", hex("0102030405060708090a0b0c")),
        elem(0x13, "amount", hex("01000000000000000000000000004030")),
        elem(0x11, "stamp", le((std::uint64_t{1700000000} << 32U) | 7U, 8)),
        elem(0x09, "when", le(static_cast<std::uint64_t>(-284643869501LL), 8)),
    });
    round_trip(value, expected);
    shapes::natives out;
    BOOST_TEST(read_all(doc({elem(0x12, "id", le(1, 8)), elem(0x13, "amount", bytes(16)),
                             elem(0x11, "stamp", le(0, 8)), elem(0x09, "when", le(0, 8))}),
                        out) == errc::type_mismatch);
    BOOST_TEST(read_all(doc({elem(0x07, "id", bytes(12)), elem(0x13, "amount", bytes(16)),
                             elem(0x12, "stamp", le(0, 8)), elem(0x09, "when", le(0, 8))}),
                        out) == errc::type_mismatch);
}

void collections() {
    round_trip(
        shapes::grid{{{1, 2}, {}, {3}}},
        doc({
            elem(0x04, "rows",
                 doc({
                     elem(0x04, "0", doc({elem(0x10, "0", i32(1)), elem(0x10, "1", i32(2))})),
                     elem(0x04, "1", doc({})),
                     elem(0x04, "2", doc({elem(0x10, "0", i32(3))})),
                 })),
        }));
    // A dynamic map root is a document; its keys come from the input.
    counts const map{{"a", 1}, {"b", -2}};
    round_trip(map, doc({
                        elem(0x12, "a", le(1, 8)),
                        elem(0x12, "b", le(static_cast<std::uint64_t>(-2), 8)),
                    }));
    // A repeated name in a unique map is refused, never dropped.
    counts out;
    BOOST_TEST(read_all(doc({elem(0x10, "x", i32(1)), elem(0x10, "x", i32(2))}), out) ==
               errc::sink_rejected);
    std::unordered_map<std::string, std::string> tags;
    BOOST_TEST(read_all(doc({elem(0x02, "k", str("a")), elem(0x02, "k", str("b"))}), tags) ==
               errc::sink_rejected);
    // A map key with a zero byte cannot be an element name.
    error_code ec;
    BOOST_TEST(test_support::take(
                   webcpp::codecs::encode(bson::format(), counts{{std::string("a\0b", 3), 1}}), ec)
                   .empty());
    BOOST_TEST(ec == errc::embedded_null);
    // Nested too: a manifest tag is an element name of an embedded document.
    model::manifest const nested{
        .files = {{.name = "a", .size = 1}},
        .tags = {{std::string("t\0", 2), "v"}},
    };
    BOOST_TEST(test_support::take(webcpp::codecs::encode(bson::format(), nested), ec).empty());
    BOOST_TEST(ec == errc::embedded_null);
    bytes pushed;
    bson::append_sink<bytes> sink(pushed);
    bson::encoder<bson::append_sink<bytes>> e(sink);
    auto const written = bson::adapters::write(e, nested);
    BOOST_TEST(!written);
    BOOST_TEST(e.error() == errc::embedded_null);
    BOOST_TEST(test_support::take(webcpp::codecs::encode(bson::format(), counts{{"\xc3", 1}}), ec)
                   .empty());
    BOOST_TEST(ec == errc::invalid_utf8);
}

void boost_destinations() {
    // Boost.Container vector.
    shapes::listing const list{{{.name = "a", .size = 1}, {.name = "b", .size = 2}}};
    auto const expected = doc({
        elem(0x04, "files", doc({elem(0x03, "0", entry("a", 1)), elem(0x03, "1", entry("b", 2))})),
    });
    round_trip(list, expected);
    // Boost.MultiIndex with a unique index on the name.
    shapes::catalog cat;
    BOOST_TEST(!read_all(expected, cat));
    BOOST_TEST_EQ(cat.files.size(), 2u);
    BOOST_TEST(cat.files.front() == (model::file_entry{"a", 1}));
    error_code ec;
    BOOST_TEST(test_support::take(webcpp::codecs::encode(bson::format(), cat), ec) == expected);
    auto const repeated = doc({
        elem(0x04, "files", doc({elem(0x03, "0", entry("a", 1)), elem(0x03, "1", entry("a", 2))})),
    });
    // The unique index refuses the second "a": reported, never discarded.
    BOOST_TEST(read_all(repeated, cat) == errc::sink_rejected);
}

/** Feed a whole document to a typed parser after reset() and check the stored value. */
template <class T>
void read_after_reset(bson::parser_for<T>& p, T const& out, bytes const& input, T const& expected) {
    p.reset();
    BOOST_TEST(!p.handler().done());
    error_code ec;
    BOOST_TEST_EQ(p.write_some(false, input, ec), input.size());
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST(p.handler().done());
    BOOST_TEST(out == expected);
}

// A typed parser is reusable after reset(), whatever ended the previous root:
// each root starts from a clean nesting count, scope count and reader.
void parser_reuse() {
    model::file_entry const expected{.name = "good", .size = 7};
    auto const good = entry("good", 7);
    wire::project_options const ignore{.unknown = wire::unknown_keys::ignore};
    error_code ec;

    // A success, then another root.
    {
        model::file_entry out;
        bson::parser_for<model::file_entry> p(bson::parse_options(), &out);
        p.write_some(false, entry("first", 1), ec);
        BOOST_TEST(!ec);
        BOOST_TEST(out == (model::file_entry{"first", 1}));
        read_after_reset(p, out, good, expected);
    }
    // A refusal at the root and one two levels down.
    {
        model::file_entry out;
        bson::parser_for<model::file_entry> p(bson::parse_options(), &out);
        p.write_some(false,
                     doc({
                         elem(0x02, "name", str("x")),
                         elem(0x10, "zzz", i32(1)),
                         elem(0x12, "length", le(1, 8)),
                     }),
                     ec);
        BOOST_TEST(ec == errc::unknown_field);
        read_after_reset(p, out, good, expected);
    }
    {
        model::manifest out;
        bson::parser_for<model::manifest> p(bson::parse_options(), &out);
        auto const files = doc(
            {elem(0x03, "0", doc({elem(0x02, "name", str("a")), elem(0x02, "extra", str("b"))}))});
        p.write_some(false, doc({elem(0x04, "files", files), elem(0x03, "tags", doc({}))}), ec);
        BOOST_TEST(ec == errc::unknown_field);
        model::manifest const value{.files = {{.name = "a.bin", .size = 1}}, .tags = {{"k", "v"}}};
        read_after_reset(p, out,
                         doc({
                             elem(0x04, "files", doc({elem(0x03, "0", entry("a.bin", 1))})),
                             elem(0x03, "tags", doc({elem(0x02, "k", str("v"))})),
                         }),
                         value);
    }
    // A malformation inside a code with scope, whose contents are hidden from
    // the reader: the boolean of the scope is 5.
    {
        model::file_entry out;
        bson::parser_for<model::file_entry> p(bson::parse_options(), &out, ignore);
        p.write_some(false,
                     doc({elem(0x0f, "w", code_with_scope("", doc({elem(0x08, "b", byte1(5))})))}),
                     ec);
        BOOST_TEST(ec == errc::invalid_boolean);
        read_after_reset(p, out, good, expected);
    }
    // fail() at every byte of a document with nesting and a code with scope.
    auto const nested = doc({
        elem(0x03, "skip", doc({elem(0x04, "a", doc({elem(0x10, "0", i32(1))}))})),
        elem(0x0f, "w", code_with_scope("f", doc({elem(0x03, "s", doc({}))}))),
        elem(0x02, "name", str("n")),
        elem(0x12, "length", le(3, 8)),
    });
    for (std::size_t k = 0; k < nested.size(); ++k) {
        model::file_entry out;
        bson::parser_for<model::file_entry> p(bson::parse_options(), &out, ignore);
        BOOST_TEST_EQ(p.write_some(true, bson::byte_view(nested).first(k), ec), k);
        BOOST_TEST(!ec);
        p.fail(errc::unsupported_value);
        BOOST_TEST_EQ(p.write_some(false, nested, ec), 0u);
        BOOST_TEST(ec == errc::unsupported_value);
        read_after_reset(p, out, nested, model::file_entry{.name = "n", .size = 3});
        read_after_reset(p, out, good, expected);
    }
    // A map root after a failed one holds the new entries only.
    {
        counts out;
        bson::parser_for<counts> p(bson::parse_options(), &out);
        p.write_some(false, doc({elem(0x10, "a", i32(1)), elem(0x02, "b", str("x"))}), ec);
        BOOST_TEST(ec == errc::type_mismatch);
        read_after_reset(p, out, doc({elem(0x10, "c", i32(3))}), counts{{"c", 3}});
    }
}

// The throwing forms report the error codes of the error_code forms.
void throwing() {
#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
    auto const input = entry("demo", 42);
    std::string const text(reinterpret_cast<char const*>(input.data()), input.size());
    model::file_entry out;
    webcpp::codecs::decode_into(bson::format(), input, out).value();
    BOOST_TEST(out == (model::file_entry{"demo", 42}));
    out = {};
    webcpp::codecs::decode_into(bson::format(), std::string_view(text), out).value();
    BOOST_TEST(out == (model::file_entry{"demo", 42}));
    auto const doc_view = bson::parse_view(input).value();
    out = {};
    bson::adapters::project(doc_view.root(), out);
    BOOST_TEST(out == (model::file_entry{"demo", 42}));
    auto const unknown = doc({elem(0x02, "name", str("x")), elem(0x10, "zzz", i32(1))});
    std::string const unknown_text(reinterpret_cast<char const*>(unknown.data()), unknown.size());
    auto const code_of = [](auto&& f) {
        try {
            f();
        } catch (boost::system::system_error const& e) {
            return e.code();
        }
        return error_code{};
    };
    BOOST_TEST(code_of([&] {
                   webcpp::codecs::decode_into(bson::format(), unknown, out).value();
               }) == errc::unknown_field);
    BOOST_TEST(code_of([&] {
                   webcpp::codecs::decode_into(bson::format(), std::string_view(unknown_text), out)
                       .value();
               }) == errc::unknown_field);
    BOOST_TEST(out == (model::file_entry{"x", 42}));
    BOOST_TEST(webcpp::codecs::decode_into(bson::format(), input, out));
    BOOST_TEST(out == (model::file_entry{"demo", 42}));
    auto const unknown_view = bson::parse_view(unknown).value();
    BOOST_TEST(code_of([&] { bson::adapters::project(unknown_view.root(), out); }) ==
               errc::unknown_field);
    BOOST_TEST(out == (model::file_entry{"demo", 42}));
#endif
}

}  // namespace

int main() {
    file_entry_bytes();
    mission_fixture();
    manifest_bytes();
    closed_records();
    integers();
    text_and_bytes();
    native_leaves();
    collections();
    boost_destinations();
    parser_reuse();
    throwing();
    return boost::report_errors();
}
