// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Typed property tests over deterministic random values.
//
// A generator (std::mt19937_64, seed 20261219) builds application values
// of a record with every supported leaf (all integer widths at their
// boundaries, raw float bits including NaN payloads, UTF-8 text, binary,
// nested sequences, maps and the shared manifest). Each value is
// serialized, then read back by decode_into, by the incremental parser split
// at a random point, by a cursor driving the typed reader and by view
// projection, which must all return the original; the serializer with a
// random chunk size must match codecs::encode. Each encoding is then mutated at
// a random byte: decode_into, the incremental parser split at the mutated
// byte and the cursor must report the same outcome (the last two at the
// same offset), and projection must agree on acceptance (views check the
// whole input first, so their first error can be another one) and on the
// value.

#include <webcpp/data_formats/ubjson/codecs.hpp>
#include "../support/result.hpp"

#include "model.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <map>
#include <print>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace test;
using model::manifest;

constexpr std::uint64_t seed = 20261219;

struct sample {
    bool flag{};
    std::int8_t i8{};
    std::uint8_t u8{};
    std::int16_t i16{};
    std::uint16_t u16{};
    std::int32_t i32{};
    std::uint32_t u32{};
    std::int64_t i64{};
    std::uint64_t u64{};
    float f{};
    double d{};
    std::string text;
    std::vector<std::byte> blob;
    std::vector<std::vector<int>> grid;
    std::map<std::string, double> weights;
    manifest m;

    bool operator==(sample const& o) const {
        return flag == o.flag && i8 == o.i8 && u8 == o.u8 && i16 == o.i16 && u16 == o.u16 &&
               i32 == o.i32 && u32 == o.u32 && i64 == o.i64 && u64 == o.u64 &&
               std::bit_cast<std::uint32_t>(f) == std::bit_cast<std::uint32_t>(o.f) &&
               std::bit_cast<std::uint64_t>(d) == std::bit_cast<std::uint64_t>(o.d) &&
               text == o.text && blob == o.blob && grid == o.grid && same(weights, o.weights) &&
               m == o.m;
    }

    static bool same(std::map<std::string, double> const& a,
                     std::map<std::string, double> const& b) {
        if (a.size() != b.size()) {
            return false;
        }
        for (auto i = a.begin(), j = b.begin(); i != a.end(); ++i, ++j) {
            if (i->first != j->first || std::bit_cast<std::uint64_t>(i->second) !=
                                            std::bit_cast<std::uint64_t>(j->second)) {
                return false;
            }
        }
        return true;
    }
};
BOOST_DESCRIBE_STRUCT(sample, (),
                      (flag, i8, u8, i16, u16, i32, u32, i64, u64, f, d, text, blob, grid, weights,
                       m))

class generator {
    std::mt19937_64 rng_;

    std::uint64_t pick(std::uint64_t n) { return rng_() % n; }

    template <class T>
    T integer() {
        // Boundaries and their neighbours are as likely as any random value.
        // The parentheses keep windows.h's min and max macros out.
        // NOLINTBEGIN(readability-redundant-parentheses)
        constexpr auto lo = (std::numeric_limits<T>::min)();
        constexpr auto hi = (std::numeric_limits<T>::max)();
        // NOLINTEND(readability-redundant-parentheses)
        switch (pick(8)) {
            case 0: return lo;
            case 1: return hi;
            case 2: return static_cast<T>(lo + 1);
            case 3: return static_cast<T>(hi - 1);
            case 4: return T{0};
            case 5: return static_cast<T>(pick(300));
            default: return static_cast<T>(rng_());
        }
    }

    std::string text() {
        static constexpr std::array<std::string_view, 9> pieces{
            "a", "Z", "name", "", "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80", "N[", "\0",
        };
        std::string s;
        for (auto n = pick(5); n != 0u; --n) {
            auto const p = pieces[pick(pieces.size())];
            s += p.empty() && (pick(2) != 0u) ? std::string(1, '\0') : std::string(p);
        }
        return s;
    }

public:
    explicit generator(std::uint64_t s) : rng_(s) {}

    sample next() {
        sample v;
        v.flag = pick(2) != 0;
        v.i8 = integer<std::int8_t>();
        v.u8 = integer<std::uint8_t>();
        v.i16 = integer<std::int16_t>();
        v.u16 = integer<std::uint16_t>();
        v.i32 = integer<std::int32_t>();
        v.u32 = integer<std::uint32_t>();
        v.i64 = integer<std::int64_t>();
        v.u64 = integer<std::uint64_t>();
        v.f = std::bit_cast<float>(static_cast<std::uint32_t>(rng_()));
        v.d = std::bit_cast<double>(rng_());
        v.text = text();
        for (auto n = pick(3) == 0 ? pick(200) : pick(4); n != 0u; --n) {
            v.blob.push_back(static_cast<std::byte>(rng_()));
        }
        for (auto rows = pick(4); rows != 0u; --rows) {
            std::vector<int> row;
            for (auto n = pick(4); n != 0u; --n) {
                row.push_back(integer<int>());
            }
            v.grid.push_back(std::move(row));
        }
        for (auto n = pick(4); n != 0u; --n) {
            v.weights[text()] = std::bit_cast<double>(rng_());
        }
        for (auto n = pick(4); n != 0u; --n) {
            v.m.files.push_back({.name = text(), .size = integer<std::uint64_t>()});
        }
        for (auto n = pick(3); n != 0u; --n) {
            v.m.tags[text()] = text();
        }
        return v;
    }

    std::size_t below(std::size_t n) { return (n != 0u) ? static_cast<std::size_t>(pick(n)) : 0; }
};

ub::encode_options lossless() {
    ub::encode_options o;
    o.non_finite = ub::non_finite::preserve;
    return o;
}

std::string drain(ub::serializer& sr, std::size_t chunk, code& ec) {
    std::string out;
    std::vector<char> buffer(chunk);
    while (!sr.done() && !ec) {
        out.append(sr.read(buffer.data(), buffer.size(), ec));
    }
    return out;
}

void round_trips_and_mutations() {
    generator g(seed);
    std::size_t total = 0;
    std::size_t accepted_mutations = 0;
    ub::serializer sr;
    for (int i = 0; i < 400; ++i) {
        auto const value = g.next();
        code ec;
        auto const text =
            test_support::take(webcpp::codecs::encode(ub::format{.output = lossless()}, value,
                                                      webcpp::codecs::tokens::return_string),
                               ec);
        auto const in = ub::as_bytes(text);
        total += in.size();
        bool ok = BOOST_TEST(!ec);
        auto const whole = read_parse<sample>(in);
        auto const split = read_split<sample>(in, g.below(in.size() + 1));
        auto const pulled = read_cursor<sample>(in);
        auto const viewed = read_view<sample>(in);
        ok = BOOST_TEST(!whole.error && whole.value == value) && ok;
        ok = BOOST_TEST(!split.error && split.value == value) && ok;
        ok = BOOST_TEST(!pulled.error && pulled.value == value) && ok;
        ok = BOOST_TEST(!viewed.error && viewed.value == value) && ok;
        sr.reset(&value, lossless());
        ok = BOOST_TEST(drain(sr, 1 + g.below(64), ec) == text && !ec) && ok;
        // One mutated byte: the same outcome for the parser, whole or split
        // at the mutation, and the cursor, the same acceptance for the views.
        bytes mutated(in.begin(), in.end());
        auto const at = g.below(mutated.size());
        mutated[at] = static_cast<std::byte>(g.below(256));
        auto const mp = read_parse<sample>(mutated);
        auto const ms = read_split<sample>(mutated, at);
        auto const mc = read_cursor<sample>(mutated);
        auto const mv = read_view<sample>(mutated);
        ok = BOOST_TEST_EQ(mp.error, mc.error) && ok;
        ok = BOOST_TEST_EQ(ms.error, mc.error) && ok;
        if (mc.error) {
            ok = BOOST_TEST_EQ(ms.offset, mc.offset) && ok;
        }
        ok = BOOST_TEST_EQ(!mp.error, !mv.error) && ok;
        if (!mp.error) {
            ++accepted_mutations;
            ok = BOOST_TEST(mp.value == mc.value && mp.value == mv.value && ms.value == mc.value) &&
                 ok;
        }
        if (!ok) {
            std::println("seed {} value {} mutated at {}: {}",
                         static_cast<unsigned long long>(seed), i, at, to_hex(in));
            return;
        }
    }
    std::println("seed {}: 400 values, {} bytes, {} mutations still valid",
                 static_cast<unsigned long long>(seed), total, accepted_mutations);
    BOOST_TEST(total > 20000);
}

}  // namespace

int main() {
    round_trips_and_mutations();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
