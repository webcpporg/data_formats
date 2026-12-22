// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The optional Codecs integration: the shared file_entry and manifest
// through codecs::encode, encoded_size and decode, exact sizes, short
// outputs that write nothing, trailing bytes and budgets.

#include "model.hpp"

#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <boost/container/vector.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace test;
using model::file_entry;
using model::manifest;
namespace codecs = webcpp::codecs;

static_assert(codecs::encodable<file_entry, ub::format> &&
              codecs::decodable<file_entry, ub::format>);
static_assert(codecs::encodable<manifest, ub::format> && codecs::decodable<manifest, ub::format>);
static_assert(codecs::encodable<std::vector<std::byte>, ub::format>);
static_assert(codecs::encodable<std::array<int, 2>, ub::format>);
static_assert(!codecs::decodable<std::array<int, 2>, ub::format>);
static_assert(!codecs::encodable<char, ub::format>);
static_assert(!codecs::decodable<char, ub::format>);

void round_trip() {
    ub::format const fmt;
    file_entry const entry{.name = "demo", .size = 42};
    auto const one = codecs::encode(fmt, entry);
    if (!BOOST_TEST(one.has_value())) {
        return;
    }
    BOOST_TEST_EQ(to_hex(std::as_bytes(std::span(*one))), entry_hex);
    BOOST_TEST_EQ(codecs::encoded_size(fmt, entry), hex(entry_hex).size());
    auto const back = codecs::decode<file_entry>(fmt, *one);
    BOOST_TEST(back && *back == entry);

    manifest const m{.files = {entry, {.name = "b", .size = 7}}, .tags = {{"k", "v"}}};
    auto const all = codecs::encode(fmt, m);
    if (!BOOST_TEST(all.has_value())) {
        return;
    }
    auto const expected = "7b 23 55 02 55 05 66 69 6c 65 73 5b 23 55 02 " + std::string(entry_hex) +
                          " 7b 23 55 02 55 04 6e 61 6d 65 53 55 01 62 55 06 6c 65 6e 67 74 68 55 07"
                          " 55 04 74 61 67 73 7b 23 55 01 55 01 6b 53 55 01 76";
    BOOST_TEST_EQ(codecs::encoded_size(fmt, m), hex(expected).size());
    BOOST_TEST_EQ(to_hex(std::as_bytes(std::span(*all))), expected);
    auto const copy = codecs::decode<manifest>(fmt, *all);
    BOOST_TEST(copy && *copy == m);

    boost::container::vector<file_entry> const files{entry};
    auto const many = codecs::encode(fmt, files);
    if (!BOOST_TEST(many.has_value())) {
        return;
    }
    BOOST_TEST_EQ(to_hex(std::as_bytes(std::span(*many))), "5b 23 55 01 " + std::string(entry_hex));
    auto const files_back = codecs::decode<boost::container::vector<file_entry>>(fmt, *many);
    BOOST_TEST(files_back && *files_back == files);

    // The mission fixture.
    std::vector<std::byte> const binary{std::byte{1}, std::byte{2}};
    auto const fixture = codecs::encode(fmt, binary);
    BOOST_TEST(fixture && to_hex(std::as_bytes(std::span(*fixture))) == "5b 24 55 23 55 02 01 02");
}

void exact_outputs() {
    ub::format const fmt;
    manifest const m{.files = {{.name = "demo", .size = 42}}, .tags = {{"k", "v"}}};
    auto const n = codecs::encoded_size(fmt, m);
    std::vector<std::uint8_t> raw(n + 1, 0xcc);
    auto const exact = codecs::encode(fmt, m, std::span<std::uint8_t>(raw));
    BOOST_TEST(exact && *exact == n);
    BOOST_TEST_EQ(raw.back(), 0xcc);
    std::ranges::fill(raw, 0xcc);
    auto const short_result = codecs::encode(fmt, m, std::span<std::uint8_t>(raw).first(n - 1));
    BOOST_TEST(!short_result && short_result.error() == codecs::error::output_too_small);
    BOOST_TEST(std::ranges::all_of(raw, [](auto x) { return x == 0xcc; }));
    // An exact span for a root whose counted containers end without bytes.
    std::vector<std::uint8_t> tight(n);
    auto const fits = codecs::encode(fmt, m, std::span<std::uint8_t>(tight));
    BOOST_TEST(fits && *fits == n);
    BOOST_TEST_EQ(to_hex(std::as_bytes(std::span(tight))), manifest_hex());
}

void failures() {
    ub::format const fmt;
    // Invalid UTF-8 is refused while sizing and while writing.
    file_entry const bad{.name = "\xff", .size = 1};
    BOOST_TEST_EQ(codecs::encoded_size(fmt, bad), 0u);
    auto const refused = codecs::encode(fmt, bad);
    BOOST_TEST(!refused && refused.error() == ub::errc::invalid_utf8);
    // An output budget makes the size unrepresentable.
    ub::format small;
    small.output.max_output_size = 4;
    file_entry const entry{.name = "demo", .size = 42};
    BOOST_TEST_EQ(codecs::encoded_size(small, entry), (std::numeric_limits<std::size_t>::max)());
    // Decoding is strict: one root, closed records, input budgets.
    auto const extra = hex(std::string(entry_hex) + " 5a");
    auto const trailing = codecs::decode<file_entry>(fmt, extra);
    BOOST_TEST(!trailing && trailing.error() == ub::errc::trailing_data);
    auto const wrong = codecs::decode<std::vector<int>>(fmt, hex(entry_hex));
    BOOST_TEST(!wrong && wrong.error() == ub::errc::type_mismatch);
    ub::format shallow;
    shallow.limits.max_depth = 1;
    auto const deep = codecs::decode<manifest>(shallow, hex(manifest_hex()));
    BOOST_TEST(!deep && deep.error() == ub::errc::depth_limit_exceeded);
}

}  // namespace

int main() {
    round_trip();
    exact_outputs();
    failures();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
