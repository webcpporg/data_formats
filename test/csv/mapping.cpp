// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The typed mapping (brief 4.7): the shared file_entry and manifest through
// Codecs, split input and projection from parse_view. Exact bytes, closed
// records; positional rows; integer, floating and boolean leaves; text versus
// bytes; one-record tables; row tables; Boost.Container and Boost.MultiIndex
// destinations; streaming typed input at every split; the typed truncation
// table of the record fixture.

#include "../support/result.hpp"

#include <webcpp/data_formats/csv.hpp>
#include <webcpp/data_formats/csv/codecs.hpp>

#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/multi_index/hashed_index.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace codecs = webcpp::codecs;
namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {
namespace model {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

struct measure {
    double value{};
    float rough{};
    std::int8_t small{};
    std::int64_t wide{};
    bool operator==(measure const&) const = default;
};
BOOST_DESCRIBE_STRUCT(measure, (), (value, rough, small, wide))

struct flag {
    std::string name;
    bool on{};
    bool operator==(flag const&) const = default;
};
BOOST_DESCRIBE_STRUCT(flag, (), (name, on))

struct blob {
    std::vector<std::byte> payload;
};
BOOST_DESCRIBE_STRUCT(blob, (), (payload))

struct renamed {
    std::string a;
    std::string b;
    bool operator==(renamed const&) const = default;
};
BOOST_DESCRIBE_STRUCT(renamed, (), (a, b))

}  // namespace model
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

// A CSV override wins over the shared Wire name.
template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::renamed::a> = "wire";
template <>
inline constexpr std::string_view
    webcpp::data_formats::csv::adapters::field_name<&model::renamed::a> = "first";

namespace {

using model::file_entry;
using files = std::vector<file_entry>;

// Shapes: what has a table form and what does not.
static_assert(csv::table_source<file_entry> && csv::table_destination<file_entry>);
static_assert(csv::table_source<files> && csv::table_destination<files>);
static_assert(csv::table_source<std::vector<std::vector<std::string>>>);
static_assert(csv::table_destination<std::vector<std::vector<std::int64_t>>>);
static_assert(csv::table_source<std::vector<std::array<std::string, 2>>>);
static_assert(!csv::table_destination<std::vector<std::array<std::string, 2>>>);
static_assert(csv::table_source<boost::container::vector<file_entry>>);
static_assert(!csv::table_source<model::manifest>);
static_assert(!csv::table_source<std::unordered_map<std::string, std::string>>);
static_assert(!csv::table_source<std::vector<model::manifest>>);
static_assert(!csv::table_source<model::blob>);
static_assert(!csv::table_source<std::string>);
static_assert(!csv::table_source<std::uint64_t>);
static_assert(!csv::table_source<std::vector<std::string>>);
static_assert(!csv::table_source<std::vector<std::vector<std::vector<std::string>>>>);
static_assert(codecs::encodable<files, csv::format> && codecs::decodable<files, csv::format>);
static_assert(!codecs::encodable<model::manifest, csv::format>);

constexpr auto fixture = "name,length\r\ndemo,42\r\n"sv;

csv::read_options positional() {
    csv::read_options o;
    o.parsing.dialect.header = csv::header_row::absent;
    return o;
}

/** Read text with every typed reader and check they agree. */
template <class T>
void agree(std::string_view text, csv::read_options const& o, error_code want,
           T const* expected = nullptr) {
    if (!want) {
        want.clear();
    }
    T a{};
    error_code into;
    into = webcpp::codecs::decode_into(csv::format{.read = o}, text, a).error();
    T b{};
    error_code view;
    auto doc = csv::parse_view(text, o.parsing);
    if (!doc) {
        view = doc.error().code;
    } else {
        csv::adapters::project(*doc, b, view, o);
    }
    auto const decoded =
        codecs::decode<T>(csv::format{.read = o, .write = csv::write_options()}, text);
    error_code const codec = decoded ? error_code{} : decoded.error();
    if (!BOOST_TEST_EQ(into, want) || !BOOST_TEST_EQ(view, want) || !BOOST_TEST_EQ(codec, want)) {
        std::cerr << "  input: " << text << '\n';
        return;
    }
    if (!want && expected) {
        BOOST_TEST(a == *expected);
        BOOST_TEST(b == *expected);
        BOOST_TEST(*decoded == *expected);
    }
}

/** Feed a typed parser in two chunks split at k. */
template <class T>
error_code split_parse(T& out, std::string_view text, std::size_t k, csv::read_options const& o) {
    csv::parser_for<T> p(o.parsing, &out, o);
    error_code ec;
    auto const n = p.write_some(true, text.substr(0, k), ec);
    if (ec) {
        return ec;
    }
    BOOST_TEST_EQ(n, k);
    static_cast<void>(p.write_some(false, text.substr(k), ec));
    if (!ec && !p.done()) {
        ec = csv::errc::invalid_state;
    }
    return ec;
}

/** Read text with the default options of the typed readers. */
template <class T>
void agree(std::string_view text, error_code want, T const* expected = nullptr) {
    agree<T>(text, csv::read_options(), want, expected);
}

void file_entry_fixture() {
    file_entry const entry{.name = "demo", .size = 42};
    error_code ec;
    std::string pushed;
    csv::string_sink sink(pushed);
    csv::encoder encoder(sink, csv::encode_options{.dialect = csv::table_dialect});
    BOOST_TEST(csv::adapters::write(encoder, entry).has_value());
    BOOST_TEST(encoder.done());
    BOOST_TEST_EQ(pushed, fixture);
    auto const encoded = codecs::encode(csv::format(), entry);
    BOOST_TEST(encoded && *encoded == fixture);
    BOOST_TEST_EQ(codecs::encoded_size(csv::format(), entry), fixture.size());
    agree<file_entry>(fixture, {}, &entry);
    // The same record as a one-element table has the same bytes.
    files const one{entry};
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format(), one), ec), fixture);
    agree<files>(fixture, {}, &one);
    // A view of a record projects too.
    auto doc = csv::parse_view(
        fixture, csv::parse_options{.dialect = csv::table_dialect, .limits = csv::limits()});
    if (BOOST_TEST(doc.has_value())) {
        file_entry row{};
        csv::adapters::project(*doc->root().at(1), row, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(row == entry);
    }
}

void manifest_files() {
    // A manifest nests a table and a map: it has no table form (compile-time
    // unsupported_shape, see negative/manifest.cpp). Its files are a table.
    model::manifest const m{
        .files =
            {
                {.name = "a.txt", .size = 1},
                {.name = "b,c", .size = 22},
                {.name = "q\"d", .size = 333},
            },
        .tags = {{"k", "v"}},
    };
    error_code ec;
    auto const text = test_support::take(webcpp::codecs::encode(csv::format(), m.files), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(text, "name,length\r\na.txt,1\r\n\"b,c\",22\r\n\"q\"\"d\",333\r\n");
    agree<files>(text, {}, &m.files);
    // The empty table keeps its header.
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format(), files{}), ec),
                  "name,length\r\n");
    files const none;
    agree<files>("name,length\r\n", {}, &none);
}

void closed_records() {
    using csv::errc;
    agree<files>("name\r\ndemo\r\n", errc::missing_field);
    agree<files>("name,length,extra\r\ndemo,42,x\r\n", errc::unknown_field);
    auto ignore = csv::read_options{};
    ignore.unknown_columns = wire::unknown_keys::ignore;
    files const one{{.name = "demo", .size = 42}};
    agree<files>("name,length,extra\r\ndemo,42,x\r\n", ignore, {}, &one);
    agree<files>("extra,length,name\r\nx,42,demo\r\n", ignore, {}, &one);
    // Columns map by name, in any order.
    agree<files>("length,name\r\n42,demo\r\n", {}, &one);
    // Header checks hold without data records.
    agree<files>("name\r\n", errc::missing_field);
    agree<files>("name,length,x\r\n", errc::unknown_field);
    // An empty name is a column no member has.
    agree<files>("name,length,\r\ndemo,42,\r\n", errc::unknown_field);
    // A name longer than every member name, in pieces split at a doubled quote
    // and at every chunk boundary, matches no member.
    constexpr auto long_name = "\"aaaaaaaaaaaaaaaa\"\"b\",length,name\r\nz,1,n\r\n"sv;
    agree<files>(long_name, errc::unknown_field);
    files const named{{.name = "n", .size = 1}};
    for (std::size_t k = 0; k <= long_name.size(); ++k) {
        files out;
        BOOST_TEST(split_parse(out, long_name, k, {}) == errc::unknown_field);
    }
    // Repeated names: the dialect refuses them, or the mapping does.
    agree<files>("name,name\r\na,b\r\n", errc::duplicate_header);
    auto dup = csv::read_options{};
    dup.parsing.dialect.duplicates = csv::duplicate_headers::allow;
    agree<files>("name,length,name\r\na,1,b\r\n", dup, errc::duplicate_key);
    auto skip_unknown = csv::read_options{};
    skip_unknown.unknown_columns = wire::unknown_keys::ignore;
    agree<files>(long_name, skip_unknown, {}, &named);
    // Positional rows without a header.
    agree<files>("demo,42\r\n", positional(), {}, &one);
    agree<files>("demo,42,x\r\n", positional(), errc::unknown_field);
    auto loose = positional();
    loose.unknown_columns = wire::unknown_keys::ignore;
    agree<files>("demo,42,x\r\n", loose, {}, &one);
    agree<files>("demo\r\n", positional(), errc::missing_field);
    // Ragged rows by name: a short row misses a member, a long one has an unknown column.
    auto ragged = csv::read_options{};
    ragged.parsing.dialect.ragged = csv::ragged_rows::allow;
    agree<files>("name,length\r\ndemo\r\n", ragged, errc::missing_field);
    agree<files>("name,length\r\ndemo,42,x\r\n", ragged, errc::unknown_field);
    // A row can omit ignored columns only after its final required column.
    ragged.unknown_columns = wire::unknown_keys::ignore;
    constexpr auto reordered = "extra,length,name,tail\r\nx,42,demo\r\n"sv;
    agree<files>(reordered, ragged, {}, &one);
    agree<files>("extra,length,name,tail\r\nx,42\r\n", ragged, errc::missing_field);
    for (std::size_t k = 0; k <= reordered.size(); ++k) {
        files out;
        BOOST_TEST(!split_parse(out, reordered, k, ragged));
        BOOST_TEST(out == one);
    }
    // The CSV override wins over the shared Wire name.
    model::renamed const r{.a = "1", .b = "2"};
    error_code ec;
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format(), r), ec),
                  "first,b\r\n1,2\r\n");
    agree<model::renamed>("first,b\r\n1,2\r\n", {}, &r);
    agree<model::renamed>("wire,b\r\n1,2\r\n", errc::unknown_field);
}

void integers() {
    using csv::errc;
    auto const one = [](std::string_view value, errc want, std::uint64_t expect = 0) {
        std::string const text = "name,length\r\nx," + std::string(value) + "\r\n";
        files const e{{.name = "x", .size = expect}};
        agree<files>(text, want, &e);
    };
    one("42", {}, 42);
    one("0", {}, 0);
    one("007", {}, 7);
    one("-0", {}, 0);
    one("18446744073709551615", {}, std::numeric_limits<std::uint64_t>::max());
    one("18446744073709551616", errc::integer_overflow);
    one("99999999999999999999999999999999999999999999999999", errc::integer_overflow);
    one("-1", errc::integer_overflow);
    one("", errc::type_mismatch);
    one("+1", errc::type_mismatch);
    one(" 1", errc::type_mismatch);
    one("1 ", errc::type_mismatch);
    one("1.0", errc::type_mismatch);
    one("x", errc::type_mismatch);
    one("\"42\"", {}, 42);
    one(R"("4""2")", errc::type_mismatch);
    // Narrow signed types check their range.
    model::measure const m{.value = 0, .rough = 0, .small = -128, .wide = -9223372036854775807 - 1};
    error_code ec;
    auto const text = test_support::take(webcpp::codecs::encode(csv::format(), m), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(text, "value,rough,small,wide\r\n0,0,-128,-9223372036854775808\r\n");
    agree<model::measure>(text, {}, &m);
    agree<model::measure>("value,rough,small,wide\r\n0,0,128,0\r\n", errc::integer_overflow);
    agree<model::measure>("value,rough,small,wide\r\n0,0,-129,0\r\n", errc::integer_overflow);
}

void floating() {
    using csv::errc;
    auto const round_trip = [](double v, std::string_view text) {
        model::measure const m{.value = v, .rough = 0.5F, .small = 0, .wide = 0};
        error_code ec;
        auto const out = test_support::take(webcpp::codecs::encode(csv::format(), m), ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(out, "value,rough,small,wide\r\n" + std::string(text) + ",0.5,0,0\r\n");
        model::measure back{};
        ec = webcpp::codecs::decode_into(csv::format(), out, back).error();
        BOOST_TEST(!ec);
        if (std::isnan(v)) {
            BOOST_TEST(std::isnan(back.value));
            BOOST_TEST_EQ(std::signbit(back.value), std::signbit(v));
        } else {
            BOOST_TEST(back.value == v);
            BOOST_TEST_EQ(std::signbit(back.value), std::signbit(v));
        }
    };
    round_trip(0.1, "0.1");
    round_trip(-0.0, "-0");
    round_trip(1e300, "1e+300");
    round_trip(5e-324, "5e-324");
    round_trip(123456789.0, "123456789");
    round_trip(std::numeric_limits<double>::infinity(), "inf");
    round_trip(-std::numeric_limits<double>::infinity(), "-inf");
    round_trip(std::numeric_limits<double>::quiet_NaN(), "nan");
    round_trip(-std::numeric_limits<double>::quiet_NaN(), "-nan");
    // A NaN payload has no text: refused, never altered.
    model::measure payload{};
    payload.value = std::bit_cast<double>(0x7FF8000000000001ULL);
    error_code ec;
    auto const nan_result = webcpp::codecs::encode(csv::format(), payload);
    BOOST_TEST(!nan_result && nan_result.error() == errc::unsupported_value);
    // Floats keep their width: 0.1f is written as its own shortest text.
    model::measure f{};
    f.rough = 0.1F;
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format(), f), ec),
                  "value,rough,small,wide\r\n0,0.1,0,0\r\n");
    auto const read = [](std::string_view value, errc want) {
        agree<model::measure>("value,rough,small,wide\r\n" + std::string(value) + ",0,0,0\r\n",
                              want);
    };
    read("1e5", {});
    read(".5", {});
    read("1.", {});
    read("1E+5", {});
    read("1e400", errc::unsupported_value);
    read("1e-400", errc::unsupported_value);
    read("+1", errc::type_mismatch);
    read(" 1", errc::type_mismatch);
    read("1e", errc::type_mismatch);
    read("INF", errc::type_mismatch);
    read("infinity", errc::type_mismatch);
    read("nan(snan)", errc::type_mismatch);
    read("0x1p3", errc::type_mismatch);
    read("", errc::type_mismatch);
    // Correct rounding: the nearest double of a long decimal.
    model::measure exact{};
    ec = webcpp::codecs::decode_into(
             csv::format(),
             "value,rough,small,wide\r\n0.1000000000000000055511151231257827,0,0,0\r\n"sv, exact)
             .error();
    BOOST_TEST(!ec);
    BOOST_TEST(exact.value == 0.1);
}

void booleans() {
    using csv::errc;
    model::flag const on{.name = "x", .on = true};
    error_code ec;
    auto const unconfigured = webcpp::codecs::encode(csv::format(), on);
    BOOST_TEST(!unconfigured && unconfigured.error() == errc::unsupported_value);
    agree<model::flag>("name,on\r\nx,true\r\n", errc::unsupported_value);
    csv::write_options w;
    w.booleans = {.true_text = "true", .false_text = "false"};
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format{.write = w}, on), ec),
                  "name,on\r\nx,true\r\n");
    csv::read_options r;
    r.booleans = w.booleans;
    agree<model::flag>("name,on\r\nx,true\r\n", r, {}, &on);
    model::flag const off{.name = "y", .on = false};
    agree<model::flag>("name,on\r\ny,false\r\n", r, {}, &off);
    agree<model::flag>("name,on\r\ny,TRUE\r\n", r, errc::type_mismatch);
    agree<model::flag>("name,on\r\ny,\r\n", r, errc::type_mismatch);
    r.booleans = {.true_text = "1", .false_text = "1"};
    agree<model::flag>("name,on\r\ny,1\r\n", r, errc::invalid_argument);
    w.booleans = {.true_text = "yes", .false_text = ""};
    auto const invalid_spelling = webcpp::codecs::encode(csv::format{.write = w}, on);
    BOOST_TEST(!invalid_spelling && invalid_spelling.error() == errc::invalid_argument);
}

void text_and_bytes() {
    using csv::errc;
    // Text is UTF-8: invalid bytes are refused in both directions.
    model::renamed const bad{.a = "\xC3", .b = "ok"};
    error_code ec;
    auto const invalid_text = webcpp::codecs::encode(csv::format(), bad);
    BOOST_TEST(!invalid_text && invalid_text.error() == errc::invalid_utf8);
    agree<model::renamed>("first,b\r\n\xC3,ok\r\n", errc::invalid_utf8);
    // Values are never trimmed, rewritten or typed.
    model::renamed const raw{.a = " =1+2 ", .b = "a,\"b\"\r\nc"};
    auto const text = test_support::take(webcpp::codecs::encode(csv::format(), raw), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(text, "first,b\r\n =1+2 ,\"a,\"\"b\"\"\r\nc\"\r\n");
    agree<model::renamed>(text, {}, &raw);
    // A value with padding can be quoted on request; it reads back the same.
    csv::write_options padded;
    padded.encoding.quote_padded = true;
    auto const quoted =
        test_support::take(webcpp::codecs::encode(csv::format{.write = padded}, raw), ec);
    BOOST_TEST_EQ(quoted, "first,b\r\n\" =1+2 \",\"a,\"\"b\"\"\r\nc\"\r\n");
    agree<model::renamed>(quoted, {}, &raw);
    // Opaque fields with text_validation::none still map to std::string.
    auto opaque = csv::read_options{};
    opaque.parsing.dialect.text = csv::text_validation::none;
    model::renamed const any{.a = "\xFF", .b = std::string("\0", 1)};
    agree<model::renamed>("first,b\r\n\xFF,\0\r\n"sv, opaque, {}, &any);
}

void containers() {
    using csv::errc;
    boost::container::vector<file_entry> const two{
        {.name = "a", .size = 1},
        {.name = "b", .size = 2},
    };
    error_code ec;
    auto const text = test_support::take(webcpp::codecs::encode(csv::format(), two), ec);
    BOOST_TEST_EQ(text, "name,length\r\na,1\r\nb,2\r\n");
    agree<boost::container::vector<file_entry>>(text, {}, &two);

    namespace mi = boost::multi_index;
    using unique_names = mi::multi_index_container<
        file_entry,
        mi::indexed_by<mi::sequenced<>,
                       mi::hashed_unique<mi::member<file_entry, std::string, &file_entry::name>>>>;
    static_assert(csv::table_destination<unique_names>);
    unique_names const source{
        file_entry{.name = "a", .size = 1},
        file_entry{.name = "b", .size = 2},
    };
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format(), source), ec), text);
    agree<unique_names>(text, {}, &source);
    // The unique index refuses a repeated name: the refusal is reported, never dropped.
    agree<unique_names>("name,length\r\na,1\r\na,2\r\n", errc::sink_rejected);
}

void one_record() {
    using csv::errc;
    agree<file_entry>("name,length\r\n", errc::record_count_mismatch);
    agree<file_entry>("name,length\r\na,1\r\nb,2\r\n", errc::record_count_mismatch);
    // The incremental reader stages one record until the table is complete.
    file_entry const initial{.name = "keep", .size = 7};
    auto keep = initial;
    error_code ec;
    auto const two = "name,length\r\na,1\r\nb,2\r\n"sv;
    auto const malformed = "name,length\r\na,x\r\n"sv;
    for (auto const text : {two, malformed}) {
        csv::read_options const options;
        csv::parser_for<file_entry> parser(options.parsing, &keep, options);
        parser.write_some(false, text, ec);
        BOOST_TEST(ec == (text == two ? errc::record_count_mismatch : errc::type_mismatch));
        BOOST_TEST(keep == initial);
    }
    // Direct reads reuse the existing record even if a later field fails.
    ec = webcpp::codecs::decode_into(csv::format(), two, keep).error();
    BOOST_TEST(ec == errc::record_count_mismatch);
    BOOST_TEST(keep == (file_entry{.name = "a", .size = 1}));
    ec = webcpp::codecs::decode_into(csv::format(), malformed, keep).error();
    BOOST_TEST(ec == errc::type_mismatch);
    BOOST_TEST(webcpp::codecs::decode_into(csv::format(), "name,length\r\nkeep,7\r\n"sv, keep));
    BOOST_TEST(keep == initial);
}

void row_tables() {
    using csv::errc;
    using rows = std::vector<std::vector<std::string>>;
    // Columns are never keys: the header is the first row of a row table.
    rows const f1{{"a", "b,b", "c\"d"}};
    agree<rows>("a,\"b,b\",\"c\"\"d\"\r\n", positional(), {}, &f1);
    rows const with_header{{"name", "length"}, {"demo", "42"}};
    agree<rows>(fixture, {}, &with_header);
    error_code ec;
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format(), with_header), ec),
                  fixture);
    // A row table of numbers converts every field.
    using numbers = std::vector<std::vector<std::int64_t>>;
    numbers const n{{1, -2}, {30, 4}};
    agree<numbers>("1,-2\r\n30,4\r\n", positional(), {}, &n);
    agree<numbers>("1,-2\r\n30,x\r\n", positional(), errc::type_mismatch);
    csv::write_options plain;
    plain.encoding.dialect.header = csv::header_row::absent;
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format{.write = plain}, n), ec),
                  "1,-2\r\n30,4\r\n");
    // Arrays are rows to write.
    std::vector<std::array<std::string, 2>> const fixed{{"x", "y"}};
    BOOST_TEST_EQ(
        test_support::take(webcpp::codecs::encode(csv::format{.write = plain}, fixed), ec),
        "x,y\r\n");
    // A header dialect cannot write an empty row table: its header would be missing.
    auto const empty_table = webcpp::codecs::encode(csv::format(), rows{});
    BOOST_TEST(!empty_table && empty_table.error() == errc::missing_header);
    // Ragged rows need the dialect's consent in both directions.
    rows const ragged{{"a"}, {"b", "c"}};
    auto const uneven = webcpp::codecs::encode(csv::format{.write = plain}, ragged);
    BOOST_TEST(!uneven && uneven.error() == errc::field_count_mismatch);
    plain.encoding.dialect.ragged = csv::ragged_rows::allow;
    BOOST_TEST_EQ(
        test_support::take(webcpp::codecs::encode(csv::format{.write = plain}, ragged), ec),
        "a\r\nb,c\r\n");
    auto loose = positional();
    loose.parsing.dialect.ragged = csv::ragged_rows::allow;
    agree<rows>("a\r\nb,c\r\n", loose, {}, &ragged);
}

void dialects() {
    // Delimiters that numbers use force quotes; every valid quote reads back.
    using table = std::vector<model::measure>;
    table const rows{
        {.value = -1.5, .rough = 2.25F, .small = -5, .wide = 7},
        {.value = 1e-300, .rough = -0.5F, .small = 0, .wide = -9223372036854775807 - 1},
    };
    auto const pairs = std::to_array<std::pair<char, char>>(
        {{'-', '\''}, {'.', '#'}, {'+', '"'}, {';', '~'}, {'e', '!'}, {'\t', ','}});
    for (auto const& [delimiter, quote] : pairs) {
        csv::write_options w;
        w.encoding.dialect.delimiter = delimiter;
        w.encoding.dialect.quote = quote;
        error_code ec;
        auto const text =
            test_support::take(webcpp::codecs::encode(csv::format{.write = w}, rows), ec);
        if (delimiter == 'e') {
            // A letter never delimits.
            BOOST_TEST(ec == csv::errc::invalid_dialect);
            continue;
        }
        BOOST_TEST(!ec);
        csv::read_options r;
        r.parsing.dialect = w.encoding.dialect;
        agree<table>(text, r, {}, &rows);
    }
    {
        csv::write_options w;
        w.encoding.dialect.delimiter = '-';
        w.encoding.dialect.quote = '\'';
        error_code ec;
        BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format{.write = w}, rows), ec),
                      "value-rough-small-wide\r\n'-1.5'-2.25-'-5'-7\r\n"
                      "'1e-300'-'-0.5'-0-'-9223372036854775808'\r\n");
    }
    // The characters of number texts never quote: refused before any byte.
    for (char const quote : {'-', '.', '+'}) {
        csv::write_options w;
        w.encoding.dialect.quote = quote;
        auto const invalid_quote = webcpp::codecs::encode(csv::format{.write = w}, rows);
        BOOST_TEST(!invalid_quote && invalid_quote.error() == csv::errc::invalid_dialect);
        csv::read_options r;
        r.parsing.dialect.quote = quote;
        agree<table>("value,rough,small,wide\r\n1,2,3,4\r\n", r, csv::errc::invalid_dialect);
    }
}

void streaming_typed_input() {
    files const one{{.name = "demo", .size = 42}};
    for (std::size_t k = 0; k <= fixture.size(); ++k) {
        files out;
        BOOST_TEST(!split_parse(out, fixture, k, {}));
        BOOST_TEST(out == one);
    }
    // One byte per write.
    {
        files out;
        csv::read_options const o;
        csv::parser_for<files> p(o.parsing, &out, o);
        error_code ec;
        for (std::size_t i = 0; i < fixture.size() && !ec; ++i) {
            static_cast<void>(p.write_some(true, fixture.substr(i, 1), ec));
        }
        p.write_some(false, nullptr, 0, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
        BOOST_TEST(out == one);
    }
    // Pieces of a quoted value and of a number, split everywhere.
    constexpr auto quoted = "name,length\r\n\"x\"\"y,z\",12345\r\n"sv;
    files const expect{{.name = "x\"y,z", .size = 12345}};
    for (std::size_t k = 0; k <= quoted.size(); ++k) {
        files out;
        BOOST_TEST(!split_parse(out, quoted, k, {}));
        BOOST_TEST(out == expect);
    }
    // The typed parser reports where it failed.
    files out;
    csv::read_options const o;
    csv::parser_for<files> p(o.parsing, &out, o);
    error_code ec;
    p.write_some(false, "name,length\r\na,1\r\nb,x\r\n"sv, ec);
    BOOST_TEST(ec == csv::errc::type_mismatch);
    // The field that does not convert: record 2, field 1, its raw slice at 20.
    BOOST_TEST((p.location() == csv::position{.offset = 20, .row = 2, .field = 1}));
    BOOST_TEST(out == (files{{.name = "a", .size = 1}}));
    // Every split of the input gives the same failure at the same position.
    auto const located = [&](std::string_view text, csv::errc want, csv::position where) {
        for (std::size_t k = 0; k <= text.size(); ++k) {
            files any;
            csv::parser_for<files> q(o.parsing, &any, o);
            error_code e;
            static_cast<void>(q.write_some(true, text.substr(0, k), e));
            if (!e) {
                static_cast<void>(q.write_some(false, text.substr(k), e));
            }
            BOOST_TEST(e == want);
            BOOST_TEST((q.location() == where));
        }
    };
    // A quoted field is located at its opening quote.
    located("length,name\r\n\"x\",b\r\n"sv, csv::errc::type_mismatch,
            {.offset = 13, .row = 1, .field = 0});
    located("name,length\r\nb,18446744073709551616\r\n"sv, csv::errc::integer_overflow,
            {.offset = 15, .row = 1, .field = 1});
    // Header checks fail as a record, at the end of the header's data.
    located("name,length,x\r\nb,1,2\r\n"sv, csv::errc::unknown_field,
            {.offset = 13, .row = 0, .field = 3});
    located("name\r\n"sv, csv::errc::missing_field, {.offset = 4, .row = 0, .field = 1});
    // A one-record destination that meets a second record fails at that record.
    {
        file_entry one_entry{};
        csv::parser_for<file_entry> q(o.parsing, &one_entry, o);
        error_code e;
        q.write_some(false, "name,length\r\na,1\r\nb,2\r\n"sv, e);
        BOOST_TEST(e == csv::errc::record_count_mismatch);
        BOOST_TEST((q.location() == csv::position{.offset = 18, .row = 2, .field = 0}));
    }
    // A parser whose dialect disagrees with the mapping about the header is refused.
    for (auto const text : {"a,b\r\nx,y\r\n"sv, ""sv}) {
        files any;
        csv::parse_options const headless;
        csv::parser_for<files> q(headless, &any, o);
        error_code e;
        q.write_some(false, text, e);
        BOOST_TEST(e == csv::errc::invalid_argument);
        BOOST_TEST(any.empty());
    }
    {
        files any;
        auto const by_position = positional();
        csv::parse_options const with_header{
            .dialect = csv::table_dialect,
            .limits = csv::limits(),
        };
        csv::parser_for<files> q(with_header, &any, by_position);
        error_code e;
        q.write_some(false, "name,length\r\nx,1\r\n"sv, e);
        BOOST_TEST(e == csv::errc::invalid_argument);
        BOOST_TEST((q.location() == csv::position{.offset = 0, .row = 0, .field = 0}));
    }
}

void typed_truncations() {
    // The truncation table of the record fixture, mapped to a table of records.
    using csv::errc;

    struct expect {
        std::size_t length;
        errc code;
        std::uint64_t value;
    };

    auto const table = std::to_array<expect>({
        {.length = 0, .code = errc::missing_header, .value = 0},
        {.length = 1, .code = errc::unknown_field, .value = 0},
        {.length = 3, .code = errc::unknown_field, .value = 0},
        {.length = 4, .code = errc::missing_field, .value = 0},
        {.length = 5, .code = errc::unknown_field, .value = 0},
        {.length = 6, .code = errc::unknown_field, .value = 0},
        {.length = 10, .code = errc::unknown_field, .value = 0},
        {.length = 11, .code = errc::success, .value = 0},
        {.length = 12, .code = errc::bare_cr, .value = 0},
        {.length = 13, .code = errc::success, .value = 0},
        {.length = 14, .code = errc::field_count_mismatch, .value = 0},
        {.length = 17, .code = errc::field_count_mismatch, .value = 0},
        {.length = 18, .code = errc::type_mismatch, .value = 0},
        {.length = 19, .code = errc::success, .value = 4},
        {.length = 20, .code = errc::success, .value = 42},
        {.length = 21, .code = errc::bare_cr, .value = 0},
        {.length = 22, .code = errc::success, .value = 42},
    });
    for (auto const& t : table) {
        auto const text = fixture.substr(0, t.length);
        files expected;
        if (t.code == errc::success && t.length > 13) {
            expected.push_back({.name = "demo", .size = t.value});
        }
        agree<files>(text, t.code == errc::success ? error_code{} : make_error_code(t.code),
                     &expected);
    }
}

void error_category() {
    // Every code has a stable value and a symbolic message.
    BOOST_TEST_EQ(std::string_view(csv::csv_category().name()), "webcpp.csv");
    for (int i = 0; i <= static_cast<int>(csv::errc::invalid_fragment); ++i) {
        BOOST_TEST_NE(csv::make_error_code(static_cast<csv::errc>(i)).message(), "unknown_error");
    }
    BOOST_TEST_EQ(csv::make_error_code(static_cast<csv::errc>(43)).message(), "unknown_error");
    BOOST_TEST_EQ(static_cast<int>(csv::errc::record_count_mismatch), 41);
    BOOST_TEST_EQ(make_error_code(csv::errc::type_mismatch).message(), "type_mismatch");
    // Shared conditions keep their CSV codes.
    namespace ad = csv::adapters::detail;
    BOOST_TEST(ad::wire_binding::error(wire::errc::sink_rejected) == csv::errc::sink_rejected);
    BOOST_TEST(ad::wire_binding::error(wire::errc::invalid_text) == csv::errc::invalid_utf8);
    BOOST_TEST(ad::wire_binding::error(wire::errc::unordered_keys) == wire::errc::unordered_keys);
}

#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
void throwing() {
    file_entry e{};
    BOOST_TEST_THROWS(
        webcpp::codecs::decode_into(csv::format(), "name,length\r\nx,y\r\n"sv, e).value(),
        boost::system::system_error);
    webcpp::codecs::decode_into(csv::format(), fixture, e).value();
    BOOST_TEST(e == (file_entry{.name = "demo", .size = 42}));
    BOOST_TEST_EQ(webcpp::codecs::encode(csv::format(), e).value(), fixture);
    model::flag const f{};
    BOOST_TEST_THROWS(static_cast<void>(webcpp::codecs::encode(csv::format(), f).value()),
                      boost::system::system_error);
    auto doc = csv::parse_view(
        fixture, csv::parse_options{.dialect = csv::table_dialect, .limits = csv::limits()});
    files out;
    csv::adapters::project(*doc, out);
    BOOST_TEST(out == (files{{.name = "demo", .size = 42}}));
    std::error_code sec;
    sec = webcpp::codecs::decode_into(csv::format(), "x"sv, e).error();
    BOOST_TEST(static_cast<bool>(sec));
}
#endif

}  // namespace

int main() {
    file_entry_fixture();
    manifest_files();
    closed_records();
    integers();
    floating();
    booleans();
    text_and_bytes();
    containers();
    one_record();
    row_tables();
    streaming_typed_input();
    dialects();
    typed_truncations();
    error_category();
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    throwing();
#endif
    return boost::report_errors();
}
