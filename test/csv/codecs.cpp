// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The optional WebCPP Codecs integration: exact sizes, round trips, caller
// spans, short output, errors and options, for the shared file_entry.

#include "harness.hpp"

#include <webcpp/data_formats/csv.hpp>
#include <webcpp/data_formats/csv/codecs.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace codecs = webcpp::codecs;
using namespace std::string_view_literals;

namespace {
namespace model {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct flag {
    bool on{};
    bool operator==(flag const&) const = default;
};
BOOST_DESCRIBE_STRUCT(flag, (), (on))

}  // namespace model
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace {

using model::file_entry;
using files = std::vector<file_entry>;

static_assert(codecs::encodable<file_entry, csv::format> &&
              codecs::decodable<file_entry, csv::format>);
static_assert(codecs::encodable<files, csv::format> && codecs::decodable<files, csv::format>);
static_assert(codecs::encodable<std::vector<std::array<std::string, 2>>, csv::format>);
static_assert(!codecs::decodable<std::vector<std::array<std::string, 2>>, csv::format>);
static_assert(!codecs::encodable<std::string, csv::format>);

// A non-suspending pass acquires the range end once, even for a record sequence.
struct counted_files {
    std::array<file_entry, 2> items{{{.name = "a", .size = 1}, {.name = "b", .size = 2}}};
    std::size_t& ends;

    [[nodiscard]] auto begin() const { return items.begin(); }

    [[nodiscard]] auto end() const {
        ++ends;
        return items.end();
    }

    [[nodiscard]] auto size() const { return items.size(); }
};

void complete_range() {
    csv::format const fmt;
    std::size_t ends{};
    counted_files const source{.ends = ends};
    constexpr auto expected = "name,length\r\na,1\r\nb,2\r\n"sv;
    BOOST_TEST_EQ(codecs::encoded_size(fmt, source), expected.size());
    BOOST_TEST_EQ(ends, 1U);
    ends = 0;
    auto const text = codecs::encode(fmt, source);
    BOOST_TEST(text && *text == expected);
    BOOST_TEST_EQ(ends, 2U);
}

void schema_header() {
    test::counting_resource names;
    auto options = csv::write_options().encoding;
    options.limits.max_header_bytes = 10;  // name + length
    webcpp::wire::count_sink sink;
    csv::encoder out(sink, options, &names);
    BOOST_TEST(csv::adapters::write(out, files{}));
    BOOST_TEST_EQ(out.bytes_written(), "name,length\r\n"sv.size());
    BOOST_TEST_EQ(names.allocations, 0U);

    // The unescaped name budget still applies in column order.
    options.limits.max_header_bytes = 9;
    csv::encoder tight(sink, options, &names);
    auto const refusal = csv::adapters::write(tight, files{});
    BOOST_TEST(!refusal && refusal.error() == csv::errc::header_limit_exceeded);
    BOOST_TEST(tight.error() == csv::errc::header_limit_exceeded);
    BOOST_TEST_EQ(tight.bytes_written(), "name"sv.size());

    // A positional table supplies its own header, without a schema proof.
    std::vector<std::array<std::string, 2>> const rows{{"x", "x"}};
    out.reset();
    auto const duplicate = csv::adapters::write(out, rows);
    BOOST_TEST(!duplicate && duplicate.error() == csv::errc::duplicate_header);
}

void round_trip() {
    csv::format const fmt = csv::format();
    file_entry const entry{.name = "demo", .size = 42};
    auto const one = codecs::encode(fmt, entry);
    if (!BOOST_TEST(one.has_value())) {
        return;
    }
    BOOST_TEST_EQ(*one, "name,length\r\ndemo,42\r\n");
    auto const back = codecs::decode<file_entry>(fmt, *one);
    BOOST_TEST(back && *back == entry);

    files const input{{.name = "a,b", .size = 1}, {.name = "c\"d", .size = 2}};
    constexpr auto expected = "name,length\r\n\"a,b\",1\r\n\"c\"\"d\",2\r\n"sv;
    BOOST_TEST_EQ(codecs::encoded_size(fmt, input), expected.size());
    auto const text = codecs::encode(fmt, input);
    BOOST_TEST(text && *text == expected);
    auto const copy = codecs::decode<files>(fmt, expected);
    BOOST_TEST(copy && *copy == input);

    // Into caller storage: exact, then one character short.
    std::array<char, expected.size() + 1> raw{};
    raw.fill('#');
    auto const exact = codecs::encode(fmt, input, std::span<char>(raw));
    BOOST_TEST(exact && *exact == expected.size());
    BOOST_TEST_EQ(std::string_view(raw.data(), expected.size()), expected);
    BOOST_TEST_EQ(raw.back(), '#');
    raw.fill('#');
    auto const shorter =
        codecs::encode(fmt, input, std::span<char>(raw).first(expected.size() - 1));
    BOOST_TEST(!shorter && shorter.error() == codecs::error::output_too_small);

    // Each row quotes a comma and doubles two literal quotes.
    files big;
    std::string escaped = "name,length\r\n";
    for (std::uint64_t i = 0; i < 2000; ++i) {
        auto const index = std::to_string(i);
        big.push_back({.name = "row " + index + ",\"q\"", .size = i});
        escaped += "\"row ";
        escaped += index;
        escaped += R"(,""q""",)";
        escaped += index;
        escaped += "\r\n";
    }
    auto const large = codecs::encode(fmt, big);
    if (BOOST_TEST(large.has_value())) {
        BOOST_TEST_EQ(large->size(), codecs::encoded_size(fmt, big));
        BOOST_TEST_EQ(*large, escaped);
        auto const restored = codecs::decode<files>(fmt, *large);
        BOOST_TEST(restored && *restored == big);
    }
    // The empty table keeps its header.
    auto const empty = codecs::encode(fmt, files{});
    BOOST_TEST(empty && *empty == "name,length\r\n");
}

void reuse_records() {
    test::counting_resource resource;
    std::pmr::vector<file_entry> out(&resource);
    out.resize(2);
    out.front().name.reserve(4096);
    auto const before = resource.allocations;
    csv::format const fmt;
    auto const failed = codecs::decode_into(fmt, "name,length\r\nx,42\r\ny,no\r\n"sv, out);
    BOOST_TEST(!failed && failed.error() == csv::errc::type_mismatch);
    constexpr auto reordered = "length,name\r\n123,\"a\"\"b\"\r\n"sv;
    if (!BOOST_TEST(codecs::decode_into(fmt, reordered, out)) || !BOOST_TEST(out.size() == 1)) {
        return;
    }
    BOOST_TEST_EQ(out.front().name, "a\"b");
    BOOST_TEST_EQ(out.front().size, 123U);
    BOOST_TEST(out.front().name.capacity() >= 4096);
    BOOST_TEST(out.get_allocator().resource() == &resource);
    BOOST_TEST_EQ(resource.allocations, before);
    BOOST_TEST(codecs::decode_into(fmt, "name,length\r\n"sv, out));
    BOOST_TEST(out.empty());
}

void reset_records() {
    csv::format const fmt;
    files rows;
    csv::parser_for<files> parser(fmt.read.parsing, &rows, fmt.read);
    boost::system::error_code ec;
    parser.write_some(true, "name,length\r\nok,1\r\nbad,\"12"sv, ec);
    BOOST_TEST(!ec && rows.size() == 1);
    parser.write_some(false, ""sv, ec);
    BOOST_TEST(ec == csv::errc::unterminated_quote);
    BOOST_TEST(rows.size() == 1 && rows[0].name == "ok" && rows[0].size == 1);
    parser.reset();
    parser.write_some(true, "length,name\r\n4"sv, ec);
    BOOST_TEST(!ec && rows.empty());
    parser.write_some(false, "2,new\r\n"sv, ec);
    BOOST_TEST(!ec && parser.done());
    BOOST_TEST(rows.size() == 1 && rows[0].name == "new" && rows[0].size == 42);
}

void reuse_rows() {
    using rows = std::vector<std::vector<std::string>>;
    csv::format const fmt;
    rows out(2, std::vector<std::string>(3, "old"));
    out.front().reserve(32);
    out[0][0].reserve(4096);
    auto const check_storage = [&] {
        BOOST_TEST(out.front().capacity() >= 32);
        BOOST_TEST(out[0][0].capacity() >= 4096);
    };

    // A shorter table drops both surplus rows and surplus cells.
    if (!BOOST_TEST(codecs::decode_into(fmt, "a,b\r\n"sv, out)) ||
        !BOOST_TEST(out == (rows{{"a", "b"}}))) {
        return;
    }
    check_storage();
    constexpr auto malformed = "c,d\r\ne,\"unfinished"sv;
    auto const failure = codecs::decode_into(fmt, malformed, out);
    BOOST_TEST(!failure && failure.error() == csv::errc::unterminated_quote);
    if (!BOOST_TEST(codecs::decode_into(fmt, "\"q\"\"q\"\r\n"sv, out)) ||
        !BOOST_TEST(out == (rows{{"q\"q"}}))) {
        return;
    }
    check_storage();

    // The incremental parser publishes only complete rows on failure.
    csv::parser_for<rows> parser(fmt.read.parsing, &out, fmt.read);
    boost::system::error_code ec;
    parser.write_some(false, malformed, ec);
    BOOST_TEST(ec == csv::errc::unterminated_quote);
    BOOST_TEST(out == (rows{{"c", "d"}}));
    parser.reset();
    parser.write_some(true, "x,\"pa"sv, ec);
    BOOST_TEST(!ec && out.empty());
    parser.write_some(false, "rt\"\r\n"sv, ec);
    BOOST_TEST(!ec && out == (rows{{"x", "part"}}));
}

void reuse_numeric_rows() {
    test::counting_resource resource;
    std::pmr::vector<std::pmr::vector<int>> out(&resource);
    out.emplace_back().reserve(8);
    auto const before = resource.allocations;
    csv::format const fmt;
    auto const failure = codecs::decode_into(fmt, "1,x\r\n"sv, out);
    BOOST_TEST(!failure && failure.error() == csv::errc::type_mismatch);
    if (!BOOST_TEST(codecs::decode_into(fmt, "2,3\r\n"sv, out)) ||
        !BOOST_TEST(out.size() == 1 && out.front().size() == 2)) {
        return;
    }
    BOOST_TEST(out.front()[0] == 2 && out.front()[1] == 3);
    BOOST_TEST(out[0].get_allocator().resource() == &resource);
    BOOST_TEST_EQ(resource.allocations, before);
}

void errors_and_options() {
    csv::format fmt;
    auto const overflow = codecs::decode<file_entry>(fmt, "name,length\r\nx,-1\r\n"sv);
    BOOST_TEST(!overflow && overflow.error() == csv::errc::integer_overflow);
    auto const unknown = codecs::decode<file_entry>(fmt, "name,length,x\r\na,1,2\r\n"sv);
    BOOST_TEST(!unknown && unknown.error() == csv::errc::unknown_field);
    auto const grammar = codecs::decode<file_entry>(fmt, "name,length\r\n\"a,1\r\n"sv);
    BOOST_TEST(!grammar && grammar.error() == csv::errc::unterminated_quote);
    auto const count = codecs::decode<file_entry>(fmt, "name,length\r\n"sv);
    BOOST_TEST(!count && count.error() == csv::errc::record_count_mismatch);
    // A bool needs spellings in both directions.
    BOOST_TEST_EQ(codecs::encoded_size(fmt, model::flag{.on = true}), 0U);
    auto const refused = codecs::encode(fmt, model::flag{.on = true});
    BOOST_TEST(!refused && refused.error() == csv::errc::unsupported_value);
    fmt.write.booleans = {.true_text = "yes", .false_text = "no"};
    fmt.read.booleans = fmt.write.booleans;
    auto const yes = codecs::encode(fmt, model::flag{.on = true});
    BOOST_TEST(yes && *yes == "on\r\nyes\r\n");
    auto const flag = codecs::decode<model::flag>(fmt, "on\r\nno\r\n"sv);
    BOOST_TEST(flag && !flag->on);
    // A budget refusal saturates the size and fails the encoding.
    fmt = {};
    fmt.write.encoding.limits.max_input_bytes = 4;
    BOOST_TEST_EQ(codecs::encoded_size(fmt, file_entry{.name = "demo", .size = 42}),
                  (std::numeric_limits<std::size_t>::max)());
    auto const budget = codecs::encode(fmt, file_entry{.name = "demo", .size = 42});
    BOOST_TEST(!budget);
    // A positional dialect with LF line breaks, on both sides.
    fmt = {};
    fmt.write.encoding.dialect.header = csv::header_row::absent;
    fmt.write.encoding.dialect.breaks = csv::line_breaks::crlf_or_lf;
    fmt.write.encoding.terminator = csv::line_break::lf;
    fmt.read.parsing.dialect = fmt.write.encoding.dialect;
    files const two{{.name = "a", .size = 1}, {.name = "b", .size = 2}};
    auto const lf = codecs::encode(fmt, two);
    BOOST_TEST(lf && *lf == "a,1\nb,2\n");
    auto const again = codecs::decode<files>(fmt, *lf);
    BOOST_TEST(again && *again == two);
}

}  // namespace

int main() {
    complete_range();
    schema_header();
    round_trip();
    reuse_records();
    reset_records();
    reuse_rows();
    reuse_numeric_rows();
    errors_and_options();
    return boost::report_errors();
}
