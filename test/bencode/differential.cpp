// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/codecs.hpp>
#include "../support/result.hpp"

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>
#include <webcpp/data_formats/bencode/adapters.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace be = webcpp::data_formats::bencode;
using boost::system::error_code;

namespace {

namespace telemetry {

// Neither declaration order nor description order matches the wire key order.
struct reading {
    std::uint64_t ticks{};
    std::string samples;
    std::int16_t channel{};
    std::uint32_t frame{};
    std::int64_t drift{};
    std::uint16_t flags{};
    std::int32_t offset{};

    bool operator==(reading const&) const = default;
};

BOOST_DESCRIBE_STRUCT(reading, (), (ticks, samples, channel, frame, drift, flags, offset))

using batch = std::vector<reading>;

// An independent encoder for this one fixed schema. No reflection, library
// codec, generic key sorting or adapter is involved in the expected bytes.
std::string reference_bytes(batch const& readings) {
    std::string s = "l";
    for (auto const& r : readings) {
        s += "d7:channeli";
        s += std::to_string(r.channel);
        s += "e5:drifti";
        s += std::to_string(r.drift);
        s += "e5:flagsi";
        s += std::to_string(r.flags);
        s += "e5:framei";
        s += std::to_string(r.frame);
        s += "e6:offseti";
        s += std::to_string(r.offset);
        s += "e7:samples";
        s += std::to_string(r.samples.size());
        s += ':';
        s += r.samples;
        s += "5:ticksi";
        s += std::to_string(r.ticks);
        s += "ee";
    }
    s += 'e';
    return s;
}

batch old_contents() {
    return {
        {
            .ticks = 42,
            .samples = "discard this record",
            .channel = -2,
            .frame = 9,
            .drift = 15,
            .flags = 3,
            .offset = 7,
        },
    };
}

void check_fragments(batch const& expected, std::string_view wire, std::size_t width) {
    auto out = old_contents();
    be::parser_for<batch> parser(be::parse_options(), &out);
    error_code ec;
    std::size_t pos = 0;
    std::array<char, 32> fragment{};
    while (pos < wire.size()) {
        auto const n = (std::min)({width, wire.size() - pos, fragment.size()});
        // Reuse and overwrite the fragment buffer. A successful adapter must
        // own each string, even when its payload straddles many writes.
        std::copy_n(wire.data() + pos, n, fragment.data());
        auto const used = parser.write_some(pos + n < wire.size(), fragment.data(), n, ec);
        fragment.fill('?');
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(used, n);
        if (ec || used != n) {
            return;
        }
        pos += n;
        BOOST_TEST(parser.done() == (pos == wire.size()));
    }
    BOOST_TEST(out == expected);
}

void check(batch const& expected) {
    auto const wire = reference_bytes(expected);
    error_code ec;
    auto const emitted = test_support::take(
        webcpp::codecs::encode(be::format(), expected, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(emitted == wire);

    auto direct = old_contents();
    ec = webcpp::codecs::decode_into(be::format(), std::string_view(wire), direct).error();
    BOOST_TEST(!ec);
    BOOST_TEST(direct == expected);

    auto projected = old_contents();
    {
        // The view borrows a copy that ends with this block, before the result is checked.
        // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
        std::string const source = wire;
        auto doc = be::views::parse_view(be::as_bytes(source));
        BOOST_TEST(doc.has_value());
        if (!doc) {
            return;
        }
        be::adapters::project(doc->root(), projected, ec);
        BOOST_TEST(!ec);
    }
    BOOST_TEST(projected == expected);
    check_fragments(expected, wire, 1);
    check_fragments(expected, wire, 17);
}

void check_boundaries(batch const& expected) {
    auto const wire = reference_bytes(expected);
    for (std::size_t i = 0; i <= wire.size(); ++i) {
        auto out = old_contents();
        be::parser_for<batch> parser(be::parse_options(), &out);
        error_code ec;
        auto const first = parser.write_some(true, wire.data(), i, ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(first, i);
        if (ec || first != i) {
            return;
        }
        auto const rest = parser.write_some(false, wire.data() + i, wire.size() - i, ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(rest, wire.size() - i);
        BOOST_TEST(parser.done());
        BOOST_TEST(out == expected);

        if (i < wire.size()) {
            auto truncated = old_contents();
            ec = webcpp::codecs::decode_into(be::format(), std::string_view(wire.data(), i),
                                             truncated)
                     .error();
            BOOST_TEST(!!ec);
        }
    }
    // Prefix parsing must stop before a second valid root.
    auto out = old_contents();
    be::parser_for<batch> parser(be::parse_options(), &out);
    error_code ec;
    auto const extra = wire + "le";
    auto const used = parser.write_some(false, extra.data(), extra.size(), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(used, wire.size());
    BOOST_TEST(parser.done() && out == expected);
    ec = webcpp::codecs::decode_into(be::format(), std::string_view(extra), out).error();
    BOOST_TEST(!!ec);
}

// A structurally valid document can still be invalid for a specific schema.
void reject(std::string_view original, std::string_view before, std::string_view after,
            bool valid_wire) {
    std::string wire(original);
    auto const pos = wire.find(before);
    BOOST_TEST(pos != std::string::npos);
    if (pos == std::string::npos) {
        return;
    }
    wire.replace(pos, before.size(), after);
    error_code ec;
    batch out;
    ec = webcpp::codecs::decode_into(be::format(), std::string_view(wire), out).error();
    BOOST_TEST(!!ec);
    auto doc = be::views::parse_view(be::as_bytes(wire));
    BOOST_TEST(doc.has_value() == valid_wire);
    if (doc) {
        ec.clear();
        batch projected;
        be::adapters::project(doc->root(), projected, ec);
        BOOST_TEST(!!ec);
    }
}

void negative_cases() {
    auto const w = reference_bytes(batch{reading{}});
    reject(w, "7:channeli0e", "7:channeli-32769e", true);
    reject(w, "5:drifti0e", "5:drifti-9223372036854775809e", true);
    reject(w, "5:flagsi0e", "5:flagsi-1e", true);
    reject(w, "5:framei0e", "5:framei4294967296e", true);
    reject(w, "6:offseti0e", "6:offseti2147483648e", true);
    reject(w, "5:ticksi0e", "5:ticksi18446744073709551616e", true);
    reject(w, "7:samples0:", "7:samplesi0e", true);
    reject(w, "5:flagsi0e", "5:flags0:", true);
    reject(w, "5:ticksi0e", "", true);
    reject(w, "5:ticks", "5:wrong", true);
    reject(w, "5:ticksi0e", "5:ticksi0e1:zi0e", true);
    reject(w, "5:ticksi0e", "5:ticksi0e5:ticksi1e", false);
    reject(w, "5:flagsi0e5:framei0e", "5:framei0e5:flagsi0e", false);
    reject(w, "5:ticksi0e", "5:ticksi00e", false);
}

void generate() {
    check({});
    check({reading{}});
    std::string octets;
    for (int i = 0; i < 256; ++i) {
        octets.push_back(static_cast<char>(i));
    }
    batch const edges{
        {
            .ticks = UINT64_MAX,
            .samples = octets,
            .channel = INT16_MIN,
            .frame = UINT32_MAX,
            .drift = INT64_MIN,
            .flags = UINT16_MAX,
            .offset = INT32_MIN,
        },
        {
            .ticks = 0,
            .samples = std::string("0:\0e\xff", 5),
            .channel = INT16_MAX,
            .frame = 0,
            .drift = INT64_MAX,
            .flags = 0,
            .offset = INT32_MAX,
        },
    };
    BOOST_TEST_EQ(reference_bytes(edges).size(), std::size_t{514});
    check(edges);
    check_boundaries(edges);

    // The engine and the reductions are specified independently of the STL's
    // distribution algorithms, keeping the corpus identical across compilers.
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp): reproducible
    std::mt19937_64 rng(0x0bd30ec05bULL);
    for (unsigned trial = 0; trial < 64; ++trial) {
        batch records(1 + (rng() % 5));
        for (auto& r : records) {
            r.ticks = rng();
            r.channel = static_cast<std::int16_t>(rng());
            r.frame = static_cast<std::uint32_t>(rng());
            r.drift = static_cast<std::int64_t>(rng());
            r.flags = static_cast<std::uint16_t>(rng());
            r.offset = static_cast<std::int32_t>(rng());
            r.samples.resize(rng() % 200);
            for (auto& c : r.samples) {
                c = static_cast<char>(rng());
            }
        }
        check(records);
    }
}
}  // namespace telemetry

}  // namespace

int main() {
    telemetry::generate();
    telemetry::negative_cases();
    return boost::report_errors();
}
