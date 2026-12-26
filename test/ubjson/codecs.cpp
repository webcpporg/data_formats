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
#include <forward_list>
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

void complete_input() {
    ub::format fmt;
    // A typed U array can deliver a block. Neither no-ops nor terminators
    // have a structural meaning inside its declared payload.
    auto const input = hex("4e 5b 24 55 23 55 04 4e 5d 00 ff 4e");
    auto const expected = hex("4e 5d 00 ff");
    bytes out(32);
    auto const capacity = out.capacity();
    auto const short_input = ub::byte_view(input).first(9);
    auto const short_result = codecs::decode_into(fmt, short_input, out);
    BOOST_TEST(!short_result && short_result.error() == ub::errc::incomplete);
    fmt.limits.max_document_size = 9;
    auto const limited = codecs::decode_into(fmt, input, out);
    BOOST_TEST(!limited && limited.error() == ub::errc::document_limit_exceeded);
    fmt = {};
    BOOST_TEST(codecs::decode_into(fmt, input, out));
    BOOST_TEST(out == expected);
    BOOST_TEST_EQ(out.capacity(), capacity);
    auto extra = input;
    extra.push_back(std::byte{'Z'});
    auto const trailing = codecs::decode_into(fmt, extra, out);
    BOOST_TEST(!trailing && trailing.error() == ub::errc::trailing_data);
    auto const empty = codecs::decode_into(fmt, hex("4e 4e"), out);
    BOOST_TEST(!empty && empty.error() == ub::errc::incomplete);
    BOOST_TEST(codecs::decode_into(fmt, hex("5b 24 55 23 55 00"), out));
    BOOST_TEST(out.empty());
}

void nested_input() {
    // The inner count ends the byte array before the next element starts.
    auto const packet = hex("4e 5b 23 55 02 5b 24 55 23 55 04 4e 5d 00 ff 5b 24 55 23 55 00 4e");
    ub::format fmt;
    std::vector<bytes> arrays(3, bytes(64));
    auto const* const storage = arrays[0].data();
    auto const decoded = codecs::decode_into(fmt, packet, arrays);
    BOOST_TEST(decoded && arrays.size() == 2);
    if (arrays.size() == 2) {
        BOOST_TEST(arrays[0] == hex("4e 5d 00 ff"));
        BOOST_TEST(arrays[0].data() == storage && arrays[1].empty());
    }

    // Skip a complete nested array, then match the two fields out of declaration order.
    auto const record =
        hex("7b 23 55 03 55 01 78 5b 23 55 01 7b 23 55 00 "
            "55 06 6c 65 6e 67 74 68 55 2a 55 04 6e 61 6d 65 53 55 01 61 4e");
    file_entry out;
    auto const closed = codecs::decode_into(fmt, record, out);
    BOOST_TEST(!closed && closed.error() == ub::errc::unknown_field);
    fmt.mapping.unknown = webcpp::wire::unknown_keys::ignore;
    BOOST_TEST(codecs::decode_into(fmt, record, out));
    BOOST_TEST(out.name == "a" && out.size == 42);
    auto const truncated = ub::byte_view(record).first(12);
    auto const failed = codecs::decode_into(fmt, truncated, out);
    BOOST_TEST(!failed && failed.error() == ub::errc::incomplete);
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

// An unsized range needs its closing byte even when the output fits exactly.
void complete_output() {
    using records = std::forward_list<file_entry>;
    using codec = codecs::value_codec<ub::format, records>;
    records const data{{.name = std::string(256, 'x'), .size = 65536}, {.name = "", .size = 0}};
    ub::format const fmt;
    auto const n = codecs::encoded_size(fmt, data);
    std::vector<std::uint8_t> expected(n);
    auto const count = codec::encode(fmt, data, expected);
    BOOST_TEST(count && *count == n);
    BOOST_TEST(!expected.empty() && expected.back() == 0x5d);

    std::vector<std::uint8_t> out(n + 2, 0xcc);
    auto const written =
        codec::encode_preflighted(fmt, data, std::span<std::uint8_t>(out).subspan(1, n));
    BOOST_TEST(written && *written == n);
    BOOST_TEST(out.front() == 0xcc && out.back() == 0xcc);
    BOOST_TEST(std::equal(expected.begin(), expected.end(), out.begin() + 1));
    auto const owned = codecs::encode(fmt, data);
    BOOST_TEST(owned && *owned == expected);
}

// Compare sized output to the pull serializer, including the marker policies.
void boundaries() {
    ub::format fmt;
    auto const check = [&]<class T>(T const& value) {
        using codec = codecs::value_codec<ub::format, T>;
        auto const encoded = codecs::encode(fmt, value);
        if (!BOOST_TEST(encoded.has_value())) {
            return;
        }
        std::vector<std::uint8_t> expected(encoded->size());
        auto const n = codec::encode(fmt, value, expected);
        BOOST_TEST(n && *n == expected.size() && expected == *encoded);
    };
    check(std::array<std::uint64_t, 4>{255, 256, INT64_MAX, UINT64_MAX});
    check(std::string("\xf0\x9f\x98\x80"));
    check(std::array<signed char, 7>{-128, -33, -32, -1, 0, 1, 127});
    for (auto const length : {0u, 255u, 256u, 32767u, 32768u}) {
        check(std::vector<std::byte>(length, std::byte{0xff}));
    }
    auto const infinity = std::numeric_limits<double>::infinity();
    auto const rejected = codecs::encode(fmt, infinity);
    BOOST_TEST(!rejected && rejected.error() == ub::errc::unsupported_value);
    fmt.output.non_finite = ub::non_finite::preserve;
    check(infinity);
    fmt.output.non_finite = ub::non_finite::null;
    check(infinity);
    fmt.output.max_depth = 0;
    auto const binary = codecs::encode(fmt, std::vector<std::byte>{});
    BOOST_TEST(!binary && binary.error() == ub::errc::depth_limit_exceeded);
}

}  // namespace

int main() {
    round_trip();
    complete_input();
    nested_input();
    exact_outputs();
    complete_output();
    boundaries();
    failures();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
