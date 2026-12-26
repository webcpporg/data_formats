// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The optional WebCPP Codecs integration: exact sizes, exact bytes, output
// that is too small, decoding into fresh values, and refusals.

#include "build.hpp"
#include "model.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson/codecs.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace codecs = webcpp::codecs;
using namespace webcpp::test;

namespace {

namespace shapes {
struct wide {
    std::uint64_t value{};
    bool operator==(wide const&) const = default;
};
BOOST_DESCRIBE_STRUCT(wide, (), (value))
}  // namespace shapes

}  // namespace

static_assert(codecs::encodable<model::file_entry, bson::format>);
static_assert(codecs::decodable<model::file_entry, bson::format>);
static_assert(codecs::encodable<model::manifest, bson::format>);
static_assert(codecs::decodable<model::manifest, bson::format>);
static_assert(codecs::encodable<std::map<std::string, std::int32_t>, bson::format>);
// A BSON value is always a document: sequences and leaves are not values of the format.
static_assert(!codecs::encodable<std::vector<model::file_entry>, bson::format>);
static_assert(!codecs::encodable<std::int32_t, bson::format>);
static_assert(!codecs::decodable<std::string, bson::format>);

namespace {

bytes as_bytes_of(std::vector<std::uint8_t> const& v) {
    auto const b = std::as_bytes(std::span(v));
    return {b.begin(), b.end()};
}

void round_trip() {
    bson::format const fmt;
    model::file_entry const entry{.name = "demo", .size = 42};
    std::string_view const empty("\x05\x00\x00\x00\x00", 5);
    using document = std::map<std::string, int>;
    document existing{{"old", 1}};
    BOOST_TEST(codecs::decode_into(fmt, empty, existing).has_value());
    BOOST_TEST(existing.empty());
    BOOST_TEST(codecs::decode<document>(fmt, empty).has_value());
    auto const encoded = codecs::encode(fmt, entry);
    if (!BOOST_TEST(encoded.has_value())) {
        return;
    }
    BOOST_TEST_EQ(to_hex(as_bytes_of(*encoded)),
                  "24000000026e616d65000500000064656d6f00126c656e677468002a0000000000000000");
    BOOST_TEST_EQ(codecs::encoded_size(fmt, entry), encoded->size());
    auto const decoded = codecs::decode<model::file_entry>(fmt, *encoded);
    BOOST_TEST(decoded && *decoded == entry);

    bson::format sorted;
    sorted.maps = bson::map_order::bytewise;
    model::manifest const m{.files = {{.name = "a", .size = 1}}, .tags = {{"z", "1"}, {"a", "2"}}};
    auto const wire_bytes = codecs::encode(sorted, m);
    if (!BOOST_TEST(wire_bytes.has_value())) {
        return;
    }
    bytes expected;
    bson::append_sink<bytes> sink(expected);
    bson::encoder<bson::append_sink<bytes>> encoder(sink);
    BOOST_TEST(bson::adapters::write(encoder, m, sorted.maps).has_value());
    BOOST_TEST(as_bytes_of(*wire_bytes) == expected);
    auto const back = codecs::decode<model::manifest>(sorted, *wire_bytes);
    BOOST_TEST(back && *back == m);

    // A large payload crosses many serializer steps.
    model::manifest big;
    for (int i = 0; i < 300; ++i) {
        big.files.push_back(
            {.name = "file-" + std::to_string(i), .size = static_cast<std::uint64_t>(i)});
    }
    auto const large = codecs::encode(fmt, big);
    BOOST_TEST(large && large->size() == codecs::encoded_size(fmt, big));
    auto const big_back = codecs::decode<model::manifest>(fmt, *large);
    BOOST_TEST(big_back && *big_back == big);
}

void output_spans() {
    bson::format const fmt;
    model::file_entry const entry{.name = "demo", .size = 42};
    auto const size = codecs::encoded_size(fmt, entry);
    std::vector<std::uint8_t> raw(size + 1, 0xcc);
    auto const exact = codecs::encode(fmt, entry, std::span<std::uint8_t>(raw));
    BOOST_TEST(exact && *exact == size);
    BOOST_TEST_EQ(raw.back(), 0xcc);
    std::ranges::fill(raw, 0xcc);
    auto const short_result =
        codecs::encode(fmt, entry, std::span<std::uint8_t>(raw).first(size - 1));
    BOOST_TEST(!short_result);
    BOOST_TEST(short_result.error() == codecs::error::output_too_small);
    BOOST_TEST(std::ranges::all_of(raw, [](auto byte) { return byte == 0xcc; }));
}

void append_document() {
    model::file_entry const entry{.name = "demo", .size = 42};
    std::size_t size = 0;
    bson::format fmt{.planned_size = &size};
    std::vector<std::uint8_t> target{0xaa, 0xbb};
    auto const append = codecs::encode(fmt, entry, codecs::tokens::append_to(target));
    BOOST_TEST(append.has_value());
    BOOST_TEST_EQ(size, 36u);
    BOOST_TEST_EQ(to_hex(as_bytes_of(target)),
                  "aabb24000000026e616d65000500000064656d6f00126c656e677468002a0000000000000000");

    // A rejection during sizing must preserve both the prefix and the size receiver.
    auto const before = target;
    size = 0;
    fmt.limits.max_key_size = 5;
    auto const refused = codecs::encode(fmt, entry, codecs::tokens::append_to(target));
    BOOST_TEST(!refused && refused.error() == bson::errc::size_limit_exceeded);
    BOOST_TEST_EQ(size, 0u);
    BOOST_TEST(target == before);
}

void complete_input() {
    // A later malformed value or trailing byte takes precedence over a
    // mapping refusal, including inside the scope of a skipped value.
    bson::format fmt;
    auto const invalid_scope = doc({elem(0x08, "flag", byte1(2))});
    auto const invalid = doc(
        {elem(0x10, "other", i32(1)), elem(0x0f, "script", code_with_scope("", invalid_scope))});
    auto const failed = codecs::decode<shapes::wide>(fmt, invalid);
    BOOST_TEST(!failed && failed.error() == bson::errc::invalid_boolean);
    auto const suffix = cat({doc({elem(0x10, "other", i32(1))}), byte1(0)});
    auto const trailing = codecs::decode<shapes::wide>(fmt, suffix);
    BOOST_TEST(!trailing && trailing.error() == bson::errc::trailing_data);

    fmt.mapping.unknown = webcpp::wire::unknown_keys::ignore;
    auto const ignored = codecs::decode<shapes::wide>(fmt, invalid);
    BOOST_TEST(!ignored && ignored.error() == bson::errc::invalid_boolean);
    auto const scope = doc({elem(0x0f, "nested", code_with_scope("x", doc({})))});
    auto const extra = doc({
        elem(0x0f, "script", code_with_scope("y", scope)),
        elem(0x0b, "pattern", cat({cstr("a"), cstr("mi")})),
        elem(0x0c, "pointer", cat({str("n"), bytes(12)})),
        elem(0x10, "value", i32(42)),
    });
    shapes::wide out{.value = 7};
    fmt.regex_options = bson::regex_option_policy::sorted;
    auto const unsorted = codecs::decode_into(fmt, extra, out);
    BOOST_TEST(!unsorted && unsorted.error() == bson::errc::unsorted_regex_options);
    fmt.regex_options = bson::regex_option_policy::preserve;
    BOOST_TEST(codecs::decode_into(fmt, extra, out));
    BOOST_TEST_EQ(out.value, 42U);

    auto const files =
        doc({elem(0x03, "1", doc({elem(0x02, "name", str("x")), elem(0x10, "length", i32(2))}))});
    auto const table = doc({elem(0x04, "files", files), elem(0x03, "tags", doc({}))});
    model::manifest values{
        .files = {{.name = "a", .size = 7}, {.name = "b", .size = 3}},
        .tags = {{"x", "y"}},
    };
    auto const strict = codecs::decode_into(fmt, table, values);
    BOOST_TEST(!strict && strict.error() == bson::errc::invalid_array_key);
    fmt.array_keys = bson::array_key_policy::accept;
    BOOST_TEST(codecs::decode_into(fmt, table, values));
    BOOST_TEST((values == model::manifest{.files = {{.name = "x", .size = 2}}, .tags = {}}));
}

void refusals() {
    bson::format const fmt;
    // uint64 above the int64 maximum is refused with the BSON code.
    shapes::wide const bad{std::uint64_t{1} << 63U};
    BOOST_TEST_EQ(codecs::encoded_size(fmt, bad), 0u);
    auto const refused = codecs::encode(fmt, bad);
    BOOST_TEST(!refused);
    BOOST_TEST(refused.error() == bson::errc::unsupported_value);
    // A size refusal reports SIZE_MAX.
    bson::format tight;
    tight.limits.max_document_size = 10;
    BOOST_TEST_EQ(codecs::encoded_size(tight, model::file_entry{"demo", 42}),
                  (std::numeric_limits<std::size_t>::max)());
    // Decoding is strict: trailing bytes, malformed input, closed records.
    auto encoded = codecs::encode(fmt, model::file_entry{.name = "demo", .size = 42});
    if (!BOOST_TEST(encoded.has_value())) {
        return;
    }
    auto with_suffix = *encoded;
    with_suffix.push_back(0);
    auto const suffix = codecs::decode<model::file_entry>(fmt, with_suffix);
    BOOST_TEST(!suffix && suffix.error() == bson::errc::trailing_data);
    auto truncated = *encoded;
    truncated.pop_back();
    auto const cut = codecs::decode<model::file_entry>(fmt, truncated);
    BOOST_TEST(!cut && cut.error() == bson::errc::document_overrun);
    auto const wrong = codecs::decode<shapes::wide>(fmt, *encoded);
    BOOST_TEST(!wrong && wrong.error() == bson::errc::unknown_field);
    bson::format lenient;
    lenient.mapping.unknown = webcpp::wire::unknown_keys::ignore;
    auto const extra = doc({elem(0x12, "value", le(5, 8)), elem(0x0a, "other", {})});
    std::vector<std::uint8_t> extra_bytes;
    for (auto b : extra) {
        extra_bytes.push_back(static_cast<std::uint8_t>(b));
    }
    auto const ignored = codecs::decode<shapes::wide>(lenient, extra_bytes);
    BOOST_TEST(ignored && ignored->value == 5u);
}

}  // namespace

int main() {
    round_trip();
    complete_input();
    output_spans();
    append_document();
    refusals();
    return boost::report_errors();
}
