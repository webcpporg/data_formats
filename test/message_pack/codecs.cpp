// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The optional Codecs integration: the shared file_entry and manifest
// through codecs::encode, codecs::decode and codecs::encoded_size, exact
// sizes, short outputs, refusals with their MessagePack codes, the text
// policy and the format's options.

#include "support/common.hpp"
#include "support/model.hpp"

#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace test;
namespace codecs = webcpp::codecs;
namespace formats = mp::formats;
using model::file_entry;
using model::manifest;
using files = boost::container::vector<file_entry>;

static_assert(codecs::encodable<file_entry, formats::message_pack_t> &&
              codecs::decodable<file_entry, formats::message_pack_t>);
static_assert(codecs::encodable<manifest, formats::message_pack_t> &&
              codecs::decodable<manifest, formats::message_pack_t>);
static_assert(codecs::encodable<files, formats::message_pack_t> &&
              codecs::decodable<files, formats::message_pack_t>);
static_assert(codecs::encodable<std::array<file_entry, 2>, formats::message_pack_t>);
static_assert(!codecs::decodable<std::array<file_entry, 2>, formats::message_pack_t>);
static_assert(!codecs::encodable<long double, formats::message_pack_t>);

std::vector<std::uint8_t> octets(bytes const& b) {
    std::vector<std::uint8_t> out;
    for (auto const x : b) {
        out.push_back(std::to_integer<std::uint8_t>(x));
    }
    return out;
}

void round_trip() {
    auto const entry = octets(hex(model::file_entry_hex));
    auto const one = codecs::encode(formats::message_pack, model::demo_entry);
    BOOST_TEST(one.has_value());
    if (one) {
        BOOST_TEST(*one == entry);
    }
    auto const decoded = codecs::decode<file_entry>(formats::message_pack, entry);
    BOOST_TEST(decoded && *decoded == model::demo_entry);

    auto const m = octets(hex(model::manifest_hex));
    BOOST_TEST_EQ(codecs::encoded_size(formats::message_pack, model::demo_manifest), m.size());
    auto const two = codecs::encode(formats::message_pack, model::demo_manifest);
    BOOST_TEST(two && *two == m);
    auto const back = codecs::decode<manifest>(formats::message_pack, m);
    BOOST_TEST(back && *back == model::demo_manifest);

    files const list{{.name = "a", .size = 1}, {.name = "b", .size = 2}};
    auto const out = codecs::encode(formats::message_pack, list);
    BOOST_TEST(out.has_value());
    if (out) {
        auto const again = codecs::decode<files>(formats::message_pack, *out);
        BOOST_TEST(again && *again == list);
    }

    // A payload larger than the serializer's buffer, every octet value included.
    file_entry big{};
    for (unsigned i = 0; i < 10240; ++i) {
        big.name.push_back(static_cast<char>('a' + (i % 26)));
    }
    big.size = 1;
    auto const large = codecs::encode(formats::message_pack, big);
    BOOST_TEST(large.has_value());
    if (large) {
        BOOST_TEST_EQ(large->size(), codecs::encoded_size(formats::message_pack, big));
        auto const copy = codecs::decode<file_entry>(formats::message_pack, *large);
        BOOST_TEST(copy && *copy == big);
    }
}

void complete_input() {
    // A rejected key wins before its malformed value. Ignoring the key
    // still requires the grammar to validate the entire skipped subtree.
    auto const malformed = octets(hex("81 a1 78 91 c1"));
    formats::message_pack_t fmt{};
    auto const closed = codecs::decode<file_entry>(fmt, malformed);
    BOOST_TEST(!closed && closed.error() == mp::errc::unknown_field);
    fmt.mapping.unknown = webcpp::wire::unknown_keys::ignore;
    auto const skipped = codecs::decode<file_entry>(fmt, malformed);
    BOOST_TEST(!skipped && skipped.error() == mp::errc::reserved_marker);

    // The next field follows a nested unknown value with two empty containers.
    auto const extra =
        octets(hex("83 a6 6c 65 6e 67 74 68 2a a1 78 92 80 91 90"
                   " a4 6e 61 6d 65 a4 64 65 6d 6f"));
    auto const result = codecs::decode<file_entry>(fmt, extra);
    BOOST_TEST(result && *result == model::demo_entry);

    using table = std::vector<std::map<std::int32_t, std::string>>;
    table out{{{1, "old"}}, {{2, "stale"}}};
    auto const duplicate = octets(hex("91 82 01 a1 61 cc 01 a1 62"));
    auto const failed = codecs::decode_into(fmt, duplicate, out);
    BOOST_TEST(!failed && failed.error() == mp::errc::sink_rejected);
    auto const valid = octets(hex("91 81 ff a2 6f 6b"));
    BOOST_TEST(codecs::decode_into(fmt, valid, out));
    BOOST_TEST((out == table{{{-1, "ok"}}}));

    // A successful root is not a request to examine the next marker.
    auto suffix = valid;
    suffix.push_back(0xc1);
    auto const trailing = codecs::decode_into(fmt, suffix, out);
    BOOST_TEST(!trailing && trailing.error() == mp::errc::trailing_data);
    for (std::size_t i = 0; i < valid.size(); ++i) {
        auto const cut = codecs::decode_into(fmt, std::span(valid).first(i), out);
        BOOST_TEST(!cut && cut.error() == mp::errc::incomplete);
    }
    BOOST_TEST(codecs::decode_into(fmt, valid, out));
    BOOST_TEST((out == table{{{-1, "ok"}}}));
}

void exact_outputs() {
    auto const m = octets(hex(model::manifest_hex));
    std::array<std::uint8_t, 64> raw{};
    raw.fill(0xcc);
    auto const exact = codecs::encode(formats::message_pack, model::demo_manifest,
                                      std::span<std::uint8_t>(raw).first(m.size()));
    BOOST_TEST(exact && *exact == m.size());
    BOOST_TEST(std::equal(m.begin(), m.end(), raw.begin()));
    BOOST_TEST(raw[m.size()] == 0xcc);

    raw.fill(0xcc);
    auto const short_result = codecs::encode(formats::message_pack, model::demo_manifest,
                                             std::span<std::uint8_t>(raw).first(m.size() - 1));
    BOOST_TEST(!short_result);
    if (!short_result) {
        BOOST_TEST(short_result.error() == codecs::error::output_too_small);
    }
    BOOST_TEST(std::ranges::all_of(raw, [](auto x) { return x == 0xcc; }));
}

void refusals() {
    // Invalid UTF-8 in a std::string: refused by default, accepted when opaque.
    file_entry const odd{.name = "\xff", .size = 1};
    BOOST_TEST_EQ(codecs::encoded_size(formats::message_pack, odd), 0u);
    auto const refused = codecs::encode(formats::message_pack, odd);
    BOOST_TEST(!refused);
    if (!refused) {
        BOOST_TEST(refused.error() == mp::errc::invalid_utf8);
    }
    formats::basic_message_pack_t<mp::text_policy::opaque> const opaque{};
    auto const raw = codecs::encode(opaque, odd);
    BOOST_TEST(raw.has_value());
    if (raw) {
        BOOST_TEST(!codecs::decode<file_entry>(formats::message_pack, *raw));
        auto const back = codecs::decode<file_entry>(opaque, *raw);
        BOOST_TEST(back && *back == odd);
    }

    // Decoding refuses trailing bytes, cut input and closed record errors.
    auto with_suffix = octets(hex(model::file_entry_hex));
    with_suffix.push_back(0xc0);
    auto const trailing = codecs::decode<file_entry>(formats::message_pack, with_suffix);
    BOOST_TEST(!trailing);
    if (!trailing) {
        BOOST_TEST(trailing.error() == mp::errc::trailing_data);
    }
    auto const unknown =
        codecs::decode<file_entry>(formats::message_pack, octets(hex("81 a1 78 c0")));
    BOOST_TEST(!unknown);
    if (!unknown) {
        BOOST_TEST(unknown.error() == mp::errc::unknown_field);
    }

    // The format's mapping policy and budgets apply.
    formats::message_pack_t lenient{};
    lenient.mapping.unknown = webcpp::wire::unknown_keys::ignore;
    auto const extra =
        octets(hex("83 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a a1 78 c0"));
    auto const ignored = codecs::decode<file_entry>(lenient, extra);
    BOOST_TEST(ignored && *ignored == model::demo_entry);
    formats::message_pack_t tight{};
    tight.writing.max_output_bytes = 4;
    BOOST_TEST_EQ(codecs::encoded_size(tight, model::demo_entry),
                  (std::numeric_limits<std::size_t>::max)());
    auto const too_long = codecs::encode(tight, model::demo_entry);
    BOOST_TEST(!too_long);
    tight.reading.max_depth = 0;
    auto const too_deep = codecs::decode<file_entry>(tight, octets(hex(model::file_entry_hex)));
    BOOST_TEST(!too_deep);
    if (!too_deep) {
        BOOST_TEST(too_deep.error() == mp::errc::depth_limit_exceeded);
    }

    // The deterministic profile orders keys.
    formats::message_pack_t sorted{};
    sorted.writing.profile = mp::encoding_profile::deterministic;
    manifest const m{.files = {}, .tags = {{"b", ""}, {"a", ""}}};
    auto const ordered = codecs::encode(sorted, m);
    BOOST_TEST(ordered.has_value());
    if (ordered) {
        BOOST_TEST_EQ(hex_of(std::as_bytes(std::span(*ordered))),
                      "82a47461677382a161a0a162a0a566696c657390");
    }
}

// A complete write bypasses the pull serializer. Check the same values through both paths.
void complete_output() {
    using codec = codecs::value_codec<formats::message_pack_t, manifest>;
    manifest const data{
        .files = {{.name = std::string(72, 'x'), .size = 65536}},
        .tags = {{"a", "value"}, {"longer", "other"}},
    };
    for (auto const profile :
         {mp::encoding_profile::general, mp::encoding_profile::deterministic}) {
        for (auto const compatibility : {false, true}) {
            formats::message_pack_t fmt{};
            fmt.writing.profile = profile;
            fmt.writing.compatibility = compatibility;
            auto const n = codecs::encoded_size(fmt, data);
            std::vector<std::uint8_t> expected(n);
            auto const count = codec::encode(fmt, data, expected);
            BOOST_TEST(count && *count == n);

            std::vector<std::uint8_t> out(n + 2, 0xcc);
            auto const written =
                codec::encode_preflighted(fmt, data, std::span<std::uint8_t>(out).subspan(1, n));
            BOOST_TEST(written && *written == n);
            BOOST_TEST(out.front() == 0xcc && out.back() == 0xcc);
            BOOST_TEST(std::equal(expected.begin(), expected.end(), out.begin() + 1));
            auto const owned = codecs::encode(fmt, data);
            BOOST_TEST(owned && *owned == expected);
        }
    }
}

// Compare the complete path to the pull serializer at each change of header width.
void boundaries() {
    formats::message_pack_t fmt{};
    auto const check = [&]<class T>(T const& value) {
        using codec = codecs::value_codec<formats::message_pack_t, T>;
        auto const encoded = codecs::encode(fmt, value);
        if (!BOOST_TEST(encoded.has_value())) {
            return;
        }
        std::vector<std::uint8_t> expected(encoded->size());
        auto const n = codec::encode(fmt, value, expected);
        BOOST_TEST(n && *n == expected.size() && expected == *encoded);
    };
    check(std::array<signed char, 7>{-128, -33, -32, -1, 0, 1, 127});
    for (auto const length : {0u, 31u, 32u, 255u, 256u, 65535u, 65536u}) {
        check(std::string(length, 'x'));
        check(std::vector<std::byte>(length, std::byte{0xff}));
    }
    check(mp::timestamp{.seconds = 1});
    check(mp::timestamp{.seconds = 1, .nanoseconds = 2});
    check(mp::timestamp{.seconds = -1, .nanoseconds = 2});
    auto const invalid = codecs::encode(fmt, mp::timestamp{.nanoseconds = 1000000000});
    BOOST_TEST(!invalid && invalid.error() == mp::errc::invalid_timestamp);

    formats::basic_message_pack_t<mp::text_policy::opaque> opaque{};
    opaque.writing.validate_utf8 = true;
    auto const bad = codecs::encode(opaque, std::string("\xff"));
    BOOST_TEST(!bad && bad.error() == mp::errc::invalid_utf8);
}

}  // namespace

int main() {
    round_trip();
    complete_input();
    exact_outputs();
    complete_output();
    boundaries();
    refusals();
    return boost::report_errors();
}
