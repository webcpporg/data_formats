// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Property tests of the typed mapping over random application values from a
// recorded seed. Encode with Codecs and read back through decode_into,
// parse_view with project, through the cursor pump and through the
// incremental parser at random splits, all equal to the original; the pull
// serializer equals the push writer at random buffer sizes; and the
// deterministic profile yields one encoding whatever the hash order of the
// tags.

#include <webcpp/data_formats/message_pack/codecs.hpp>
#include "../support/result.hpp"

#include "support/common.hpp"
#include "support/model.hpp"

#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <map>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace test;
namespace wire = webcpp::wire;
namespace adapters = mp::adapters;
using model::file_entry;

// The seed of every run; a failure prints the value index under it.
constexpr std::uint64_t seed = 0x77697265ULL;
constexpr int rounds = 300;

/** splitmix64: small, fast and the same on every target. */
struct generator {
    std::uint64_t state;

    std::uint64_t next() {
        auto z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30u)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27u)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31u);
    }

    std::uint64_t below(std::uint64_t n) { return (n != 0u) ? next() % n : 0; }
};

struct sample {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    std::map<std::int64_t, std::vector<std::byte>> blobs;
    std::vector<double> numbers;
    float ratio{};
    bool flag{};
    mp::timestamp at;
    std::int8_t tiny{};

    bool operator==(sample const& o) const {
        // Floats compare by bits, so NaN payloads and signed zeroes count.
        if (numbers.size() != o.numbers.size()) {
            return false;
        }
        for (std::size_t i = 0; i < numbers.size(); ++i) {
            if (std::bit_cast<std::uint64_t>(numbers[i]) !=
                std::bit_cast<std::uint64_t>(o.numbers[i])) {
                return false;
            }
        }
        return files == o.files && tags == o.tags && blobs == o.blobs &&
               std::bit_cast<std::uint32_t>(ratio) == std::bit_cast<std::uint32_t>(o.ratio) &&
               flag == o.flag && at == o.at && tiny == o.tiny;
    }
};
BOOST_DESCRIBE_STRUCT(sample, (), (files, tags, blobs, numbers, ratio, flag, at, tiny))

/** Valid UTF-8 of random length, with multibyte sequences. */
std::string random_text(generator& g) {
    static constexpr auto pieces = std::to_array<std::string_view>({
        "a",
        "Z",
        "0",
        " ",
        "\xc3\xa9",
        "\xe2\x82\xac",
        "\xf0\x9f\x98\x80",
        std::string_view("\0", 1),
    });
    std::string out;
    auto n = g.below(4) == 0 ? 20 + g.below(60) : g.below(8);
    while ((n--) != 0u) {
        out += pieces[g.below(std::size(pieces))];
    }
    return out;
}

sample random_sample(generator& g) {
    sample s;
    for (auto n = g.below(5); (n--) != 0u;) {
        s.files.push_back({.name = random_text(g), .size = g.next() >> g.below(64)});
    }
    for (auto n = g.below(6); (n--) != 0u;) {
        s.tags.emplace(random_text(g), random_text(g));
    }
    for (auto n = g.below(4); (n--) != 0u;) {
        std::vector<std::byte> b(g.below(300));
        for (auto& x : b) {
            x = static_cast<std::byte>(g.next());
        }
        // An arithmetic shift, defined since C++20, spreads keys over every magnitude, signs kept.
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        s.blobs.emplace(static_cast<std::int64_t>(g.next()) >> g.below(64), std::move(b));
    }
    for (auto n = g.below(4); (n--) != 0u;) {
        s.numbers.push_back(std::bit_cast<double>(g.next()));
    }
    s.ratio = std::bit_cast<float>(static_cast<std::uint32_t>(g.next()));
    s.flag = g.below(2) == 1;
    // The same arithmetic shift spreads the seconds over every magnitude, signs kept.
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    auto const seconds = static_cast<std::int64_t>(g.next()) >> g.below(64);
    s.at = {
        .seconds = seconds,
        .nanoseconds = static_cast<std::uint32_t>(g.below(mp::nanoseconds_per_second)),
    };
    s.tiny = static_cast<std::int8_t>(g.next());
    return s;
}

void round_trips() {
    generator g{seed};
    mp::serializer sr;
    for (int i = 0; i < rounds; ++i) {
        auto const value = random_sample(g);
        error_code ec;
        auto const encoded =
            test_support::take(webcpp::codecs::encode(mp::formats::message_pack_t(), value), ec);
        if (!BOOST_TEST(!ec)) {
            std::println("seed {:x} value {}: encode {}", static_cast<unsigned long long>(seed), i,
                         ec.message());
            continue;
        }

        // The push writer and the pull serializer at a random buffer size agree.
        bytes pushed;
        mp::encoder writer(mp::append_sink<bytes>(pushed), mp::encode_options{});
        BOOST_TEST(adapters::write(writer, value).has_value());
        BOOST_TEST(pushed == encoded);
        sr.reset(&value);
        std::vector<std::byte> buffer(1 + g.below(64));
        bytes pulled;
        while (!sr.done() && !ec) {
            auto const chunk = sr.read(std::span<std::byte>(buffer), ec);
            pulled.insert(pulled.end(), chunk.begin(), chunk.end());
        }
        BOOST_TEST(!ec);
        BOOST_TEST(pulled == encoded);

        // Every input path reads the same value back.
        sample direct{};
        ec = webcpp::codecs::decode_into(mp::formats::message_pack_t(), mp::byte_view(encoded),
                                         direct)
                 .error();
        BOOST_TEST(!ec);
        auto const doc = mp::parse_view(encoded);
        sample viewed{};
        if (BOOST_TEST(doc.has_value())) {
            adapters::project(doc->root(), viewed, ec);
        }
        BOOST_TEST(!ec);
        sample pumped{};
        mp::cursor c(encoded);
        adapters::typed_reader<sample> reader(pumped);
        BOOST_TEST(wire::drive(c, reader, ec) == wire::drive_status::stopped);
        BOOST_TEST(!ec);
        sample streamed{};
        mp::parser_for<sample> p(mp::parse_options(), &streamed);
        std::size_t at = 0;
        while (!ec && !p.done()) {
            auto const n = (std::min)(encoded.size() - at, static_cast<std::size_t>(g.below(40)));
            at += p.write_some(at + n < encoded.size(), mp::byte_view(encoded).subspan(at, n), ec);
        }
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(at, encoded.size());
        bool const same =
            direct == value && viewed == value && pumped == value && streamed == value;
        if (!BOOST_TEST(same)) {
            std::println("seed {:x} value {} differs", static_cast<unsigned long long>(seed), i);
        }
    }
}

void deterministic() {
    generator g{seed ^ 0xd5u};
    mp::encode_options options{};
    options.profile = mp::encoding_profile::deterministic;
    for (int i = 0; i < rounds / 3; ++i) {
        auto const value = random_sample(g);
        // The same tags inserted in another order hash into another iteration order.
        sample other = value;
        other.tags.clear();
        other.tags.rehash(64);
        std::vector<std::pair<std::string, std::string>> entries(value.tags.begin(),
                                                                 value.tags.end());
        for (auto& entrie : std::views::reverse(entries)) {
            other.tags.insert(entrie);
        }
        error_code ec;
        auto const a = test_support::take(
            webcpp::codecs::encode(mp::formats::message_pack_t{.writing = options}, value), ec);
        BOOST_TEST(!ec);
        auto const b = test_support::take(
            webcpp::codecs::encode(mp::formats::message_pack_t{.writing = options}, other), ec);
        BOOST_TEST(!ec);
        BOOST_TEST(a == b);
        sample back{};
        ec = webcpp::codecs::decode_into(mp::formats::message_pack_t(), mp::byte_view(a), back)
                 .error();
        BOOST_TEST(!ec);
        BOOST_TEST(back == value);
        // Re-encoding the events of the cursor under the profile keeps the bytes.
        bytes again;
        mp::encoder writer(mp::append_sink<bytes>(again), options);
        mp::cursor c(a);
        while (!c.done() && !ec) {
            if (!writer.write_event(c.current())) {
                ec = writer.error();
            }
            c.next(ec);
        }
        BOOST_TEST(!ec);
        BOOST_TEST(again == a);
    }
}

}  // namespace

int main() {
    round_trips();
    deterministic();
    return boost::report_errors();
}
