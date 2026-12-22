// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Typed properties over deterministic random values (splitmix64, seed
// recorded below): serialize equals the push encoder and the serializer at
// random buffer sizes; decode_into, the streaming typed parser at a random
// split, parse_view with project and the generic cursor path all recover the
// value; the parser, the cursor and the views produce one trace; and the
// generic bridge copies the bytes exactly.

#include <webcpp/data_formats/bson/codecs.hpp>
#include "../support/result.hpp"

#include "build.hpp"
#include "model.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <map>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using namespace webcpp::test;

namespace {

namespace shapes {

/** A record with every leaf kind and nested collections. */
struct sample {
    std::string label;
    std::int32_t small{};
    std::int64_t big{};
    std::uint32_t count{};
    double ratio{};
    bool flag{};
    std::vector<std::byte> blob;
    bson::object_id id;
    bson::utc_datetime when;
    std::vector<model::file_entry> files;
    std::map<std::string, std::vector<std::int64_t>> series;
    std::vector<std::vector<std::string>> words;

    bool operator==(sample const& o) const {
        return label == o.label && small == o.small && big == o.big && count == o.count &&
               std::bit_cast<std::uint64_t>(ratio) == std::bit_cast<std::uint64_t>(o.ratio) &&
               flag == o.flag && blob == o.blob && id == o.id && when == o.when &&
               files == o.files && series == o.series && words == o.words;
    }
};
BOOST_DESCRIBE_STRUCT(sample, (),
                      (label, small, big, count, ratio, flag, blob, id, when, files, series, words))

}  // namespace shapes

/** The recorded seed of every run. */
constexpr std::uint64_t seed = 0xb50e'7e57'2026'1219ULL;

/** splitmix64: small, fast and identical on every platform. */
struct splitmix {
    std::uint64_t state;

    std::uint64_t next() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }

    std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }
};

std::string text(splitmix& r, bool zeros) {
    static constexpr auto pieces = std::to_array<std::string_view>({
        "a",
        "key",
        "\xc3\xa9",
        "\xe2\x98\x86",
        "\xf0\x9f\x98\x80",
        " ",
        "$",
        ".",
    });
    std::string s;
    auto const n = r.below(5);
    for (std::size_t i = 0; i < n; ++i) {
        s += pieces[r.below(pieces.size())];
    }
    if (zeros && r.below(4) == 0) {
        s += std::string_view("\0z", 2);
    }
    return s;
}

shapes::sample generate(splitmix& r) {
    shapes::sample s;
    s.label = text(r, true);
    s.small = static_cast<std::int32_t>(r.next());
    s.big = static_cast<std::int64_t>(r.next());
    s.count = static_cast<std::uint32_t>(r.next());
    s.ratio = std::bit_cast<double>(r.next());
    s.flag = r.below(2) == 0;
    s.blob.resize(r.below(40));
    for (auto& b : s.blob) {
        b = static_cast<std::byte>(r.next());
    }
    for (auto& b : s.id.bytes) {
        b = static_cast<std::byte>(r.next());
    }
    s.when.milliseconds = static_cast<std::int64_t>(r.next());
    auto const files = r.below(5);
    for (std::size_t i = 0; i < files; ++i) {
        s.files.push_back({.name = text(r, true), .size = r.next() >> 1U});
    }
    auto const series = r.below(4);
    for (std::size_t i = 0; i < series; ++i) {
        auto& values = s.series[text(r, false)];
        auto const n = r.below(6);
        for (std::size_t k = 0; k < n; ++k) {
            values.push_back(static_cast<std::int64_t>(r.next()));
        }
    }
    auto const rows = r.below(3);
    for (std::size_t i = 0; i < rows; ++i) {
        s.words.emplace_back();
        auto const n = r.below(3);
        for (std::size_t k = 0; k < n; ++k) {
            s.words.back().push_back(text(r, true));
        }
    }
    return s;
}

bytes copy_generic(bytes const& input, error_code& ec) {
    bytes out;
    bson::append_sink<bytes> sink(out);
    bson::encoder<bson::append_sink<bytes>> e(sink);
    bson::adapters::event_writer<bson::append_sink<bytes>> w{e};
    bson::adapters::encoder_visitor<decltype(w)> v{w};
    bson::wire_cursor in(input, ec);
    if (!ec) {
        wire::drive(in, v, ec);
    }
    return out;
}

void check(shapes::sample const& value, splitmix& r) {
    error_code ec;
    auto const bytes_out = test_support::take(webcpp::codecs::encode(bson::format(), value), ec);
    if (!BOOST_TEST(!ec)) {
        return;
    }
    // The push encoder agrees.
    bytes pushed;
    bson::append_sink<bytes> sink(pushed);
    bson::encoder<bson::append_sink<bytes>> e(sink);
    BOOST_TEST(bson::adapters::write(e, value).has_value());
    BOOST_TEST(pushed == bytes_out);
    // The serializer agrees at a random buffer size.
    bson::serializer sr;
    sr.reset(&value);
    std::vector<std::byte> buffer(1 + r.below(64));
    bytes pulled;
    while (!sr.done() && !ec) {
        auto const part = sr.read(buffer, ec);
        pulled.insert(pulled.end(), part.begin(), part.end());
    }
    BOOST_TEST(!ec);
    BOOST_TEST(pulled == bytes_out);
    // Every typed path recovers the value.
    shapes::sample a;
    ec = webcpp::codecs::decode_into(bson::format(), bytes_out, a).error();
    BOOST_TEST(!ec);
    BOOST_TEST(a == value);
    shapes::sample b;
    {
        bson::parser_for<shapes::sample> p(bson::parse_options(), &b);
        auto const split = r.below(bytes_out.size() + 1);
        auto const view = bson::byte_view(bytes_out);
        auto const n = p.write_some(true, view.first(split), ec);
        BOOST_TEST_EQ(n, split);
        p.write_some(false, view.subspan(split), ec);
        BOOST_TEST(!ec);
        BOOST_TEST(p.handler().done());
    }
    BOOST_TEST(b == value);
    shapes::sample c;
    auto doc = bson::parse_view(bytes_out);
    if (BOOST_TEST(doc.has_value())) {
        bson::adapters::project(doc->root(), c, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(c == value);
    }
    shapes::sample d;
    {
        bson::wire_cursor in(bytes_out, ec);
        bson::adapters::typed_reader<shapes::sample> reader(d);
        wire::drive(in, reader, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(reader.done());
    }
    BOOST_TEST(d == value);
    // The three readers agree, and the bridge copies the bytes.
    auto const tp = via_parser(bytes_out);
    auto const tc = via_cursor(bytes_out);
    auto const tv = via_view(bytes_out);
    BOOST_TEST(tp.ok && tc.ok && tv.ok);
    BOOST_TEST(tp.trace == tc.trace);
    BOOST_TEST(tc.trace == tv.trace);
    BOOST_TEST(copy_generic(bytes_out, ec) == bytes_out);
    BOOST_TEST(!ec);
}

}  // namespace

int main() {
    splitmix r{seed};
    constexpr std::size_t rounds = 300;
    for (std::size_t i = 0; i < rounds; ++i) {
        check(generate(r), r);
    }
    std::println("property: {} random values, seed 0x{:016x}", rounds, seed);
    return boost::report_errors();
}
