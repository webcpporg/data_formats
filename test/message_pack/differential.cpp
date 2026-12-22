// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Differential and property tests over random documents from a recorded
// seed: the encoder writes random valid values with random legal widths;
// the cursor, the view, the whole-input parser and the chunked parser must
// produce the same exact events; copying events reproduces the bytes;
// a minimal re-encoding keeps the values; and random mutations are judged
// alike by every reader.

#include "support/common.hpp"

#include <boost/core/lightweight_test.hpp>

#include <bit>
#include <cstdint>
#include <print>
#include <string>
#include <vector>

namespace {

using namespace test;
using enc = mp::encoder<mp::append_sink<bytes>>;

// The seed of every run; a failure prints the document index under it.
constexpr std::uint64_t seed = 0x6d657373616765ULL;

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

    bool chance(unsigned percent) { return below(100) < percent; }
};

bytes random_bytes(generator& g, std::size_t n) {
    bytes out(n);
    for (auto& b : out) {
        b = static_cast<std::byte>(g.next());
    }
    return out;
}

std::uint64_t random_length(generator& g) {
    switch (g.below(8)) {
        case 0: return 0;
        case 1: return 31 + g.below(3);
        case 2: return 250 + g.below(10);
        default: return g.below(20);
    }
}

template <class Pick>
mp::format pick(generator& g, std::vector<mp::format> const& candidates, Pick holds,
                mp::format minimal) {
    if (!g.chance(30)) {
        return minimal;
    }
    std::vector<mp::format> usable;
    for (auto const f : candidates) {
        if (holds(f)) {
            usable.push_back(f);
        }
    }
    return usable.empty() ? minimal : usable[g.below(usable.size())];
}

using enum mp::format;

void sized(enc& e, generator& g, mp::kind k, std::uint64_t n, std::int8_t type,
           mp::byte_view data) {
    std::vector<mp::format> candidates;
    switch (k) {
        case mp::kind::str: candidates = {fixstr, str8, str16, str32}; break;
        case mp::kind::bin: candidates = {bin8, bin16, bin32}; break;
        case mp::kind::ext:
            candidates = {fixext1, fixext2, fixext4, fixext8, fixext16, ext8, ext16, ext32};
            break;
        case mp::kind::array: candidates = {fixarray, array16, array32}; break;
        default: candidates = {fixmap, map16, map32}; break;
    }
    auto const holds = [&](mp::format f) {
        auto const& t = mp::detail::traits(f);
        if (k == mp::kind::ext && t.length_bytes == 0) {
            return n == t.capacity;
        }
        return n <= t.capacity;
    };
    if (!g.chance(30)) {
        switch (k) {
            case mp::kind::str: (void)e.str(mp::as_text(data)); return;
            case mp::kind::bin: (void)e.bin(data); return;
            case mp::kind::ext: (void)e.ext(type, data); return;
            case mp::kind::array: (void)e.begin_array(n); return;
            default: (void)e.begin_map(n); return;
        }
    }
    std::vector<mp::format> usable;
    for (auto const f : candidates) {
        if (holds(f)) {
            usable.push_back(f);
        }
    }
    auto const f = usable[g.below(usable.size())];
    switch (k) {
        case mp::kind::str: (void)e.str(mp::as_text(data), f); return;
        case mp::kind::bin: (void)e.bin(data, f); return;
        case mp::kind::ext: (void)e.ext(type, data, f); return;
        case mp::kind::array: (void)e.begin_array(n, f); return;
        default: (void)e.begin_map(n, f); return;
    }
}

// An integer in any format that holds it, minimal or not.
void random_integer(enc& e, generator& g) {
    auto bits = g.next() >> g.below(64);
    bool const negative = g.chance(40) && bits != 0;
    if (negative) {
        bits = static_cast<std::uint64_t>(-static_cast<std::int64_t>(bits >> 1u) - 1);
    }
    auto const minimal = mp::detail::minimal_integer(negative, bits);
    auto const f = pick(
        g,
        {
            positive_fixint,
            negative_fixint,
            uint8,
            uint16,
            uint32,
            uint64,
            int8,
            int16,
            int32,
            int64,
        },
        [&](mp::format c) { return mp::detail::holds_integer(c, negative, bits); }, minimal);
    if (negative) {
        (void)e.integer(static_cast<std::int64_t>(bits), f);
    } else {
        (void)e.integer(bits, f);
    }
}

// A timestamp, or an application extension of a random type.
void random_ext(enc& e, generator& g) {
    if (g.chance(30)) {
        mp::timestamp t{
            .seconds = static_cast<std::int64_t>(g.next() >> (1 + g.below(63))),
            .nanoseconds = static_cast<std::uint32_t>(g.below(1000000000)),
        };
        if (g.chance(50)) {
            t.seconds = -t.seconds;
        }
        if (g.chance(30)) {
            t.nanoseconds = 0;
        }
        (void)e.timestamp(t);
        return;
    }
    auto type = static_cast<std::int8_t>(g.next());
    if (type == -1) {
        type = 0;
    }
    auto const data = random_bytes(g, random_length(g));
    sized(e, g, mp::kind::ext, data.size(), type, data);
}

// Containers recurse into value for their members, at most four deep.
// NOLINTNEXTLINE(misc-no-recursion)
void value(enc& e, generator& g, int depth) {
    // Roots are containers half of the time; nesting stops at depth four.
    auto const choice = depth == 0 && g.chance(50) ? 9 + g.below(3) : g.below(depth < 4 ? 12 : 9);
    switch (choice) {
        case 0: (void)e.nil(); return;
        case 1: (void)e.boolean(g.chance(50)); return;
        case 2:
        case 3: random_integer(e, g); return;
        case 4: {
            auto bits = g.next();
            if (g.chance(20)) {
                bits |= 0x7ff0000000000000ULL;  // infinities and NaNs with payloads
            }
            if (g.chance(50)) {
                (void)e.floating(mp::float_bits{.width = 32, .bits = bits & 0xffffffffULL});
            } else {
                (void)e.floating(mp::float_bits{.width = 64, .bits = bits});
            }
            return;
        }
        case 5: {
            auto const data = random_bytes(g, random_length(g));
            sized(e, g, mp::kind::str, data.size(), 0, data);
            return;
        }
        case 6: {
            auto const data = random_bytes(g, random_length(g));
            sized(e, g, mp::kind::bin, data.size(), 0, data);
            return;
        }
        case 7: random_ext(e, g); return;
        case 8: {
            // A non-minimal timestamp layout read back from its bytes.
            auto const payload = mp::encode_timestamp({.seconds = 1, .nanoseconds = 2});
            (void)e.ext(-1, payload->data(), ext8);
            return;
        }
        case 9:
        case 10: {
            auto const n = g.below(9);
            sized(e, g, mp::kind::array, n, 0, {});
            for (std::uint64_t i = 0; i < n; ++i) {
                value(e, g, depth + 1);
            }
            (void)e.end_array();
            return;
        }
        default: {
            auto const n = g.below(7);
            sized(e, g, mp::kind::map, n, 0, {});
            for (std::uint64_t i = 0; i < 2 * n; ++i) {
                value(e, g, depth + 1);
            }
            (void)e.end_map();
            return;
        }
    }
}

/** Re-encode the values of a document in minimal formats. */
bytes minimal_copy(mp::byte_view input) {
    bytes out;
    mp::append_sink<bytes> const sink(out);
    enc e(sink);
    mp::cursor c(input);
    error_code ec;
    while (!c.done()) {
        auto const& ev = c.current();
        switch (ev.kind) {
            case mp::event_kind::integer:
                if (ev.negative) {
                    (void)e.integer(static_cast<std::int64_t>(ev.bits));
                } else {
                    (void)e.integer(ev.bits);
                }
                break;
            case mp::event_kind::str: (void)e.str(mp::as_text(ev.data)); break;
            case mp::event_kind::bin: (void)e.bin(ev.data); break;
            case mp::event_kind::ext: (void)e.ext(ev.ext_type, ev.data); break;
            case mp::event_kind::begin_array: (void)e.begin_array(ev.size); break;
            case mp::event_kind::begin_map: (void)e.begin_map(ev.size); break;
            default: (void)e.write_event(ev); break;
        }
        c.next(ec);
    }
    BOOST_TEST(e.done());
    return out;
}

bytes event_copy(mp::byte_view input) {
    bytes out;
    mp::append_sink<bytes> const sink(out);
    enc e(sink);
    mp::cursor c(input);
    error_code ec;
    while (!c.done()) {
        (void)e.write_event(c.current());
        c.next(ec);
    }
    return e.done() ? out : bytes{};
}

bool judged_alike(mp::byte_view input, std::size_t chunk) {
    auto const cursor = by_cursor(input);
    auto const view = by_view(input);
    auto const whole = by_parser(input);
    auto const pieces = by_parser(input, chunk);
    bool ok = BOOST_TEST(agree(cursor, view));
    ok = BOOST_TEST(agree(cursor, whole)) && ok;
    ok = BOOST_TEST_EQ(!pieces.ec, !cursor.ec) && ok;
    if (!cursor.ec) {
        ok = BOOST_TEST(pieces.events == cursor.events) && ok;
        ok = BOOST_TEST_EQ(hex_of(event_copy(input)), hex_of(input)) && ok;
    }
    return ok;
}

void random_documents() {
    generator g{seed};
    constexpr std::size_t count = 3000;
    std::size_t accepted_mutations = 0;
    for (std::size_t i = 0; i < count; ++i) {
        bytes doc;
        {
            mp::append_sink<bytes> const sink(doc);
            enc e(sink);
            value(e, g, 0);
            if (!BOOST_TEST(e.done())) {
                auto const why = e.error().message();
                std::println("seed {:x} document {}: encoder {}",
                             static_cast<unsigned long long>(seed), i, why);
                continue;
            }
        }
        auto const chunk = 1 + g.below(7);
        if (!judged_alike(doc, chunk)) {
            std::println("seed {:x} document {}: {}", static_cast<unsigned long long>(seed), i,
                         hex_of(doc).substr(0, 120));
        }
        BOOST_TEST(!by_cursor(doc).ec);
        // Values survive a minimal re-encoding, which is never longer.
        auto const small = minimal_copy(doc);
        BOOST_TEST(small.size() <= doc.size());
        BOOST_TEST(joined(by_cursor(small, {}, mp::framing::single, false).events) ==
                   joined(by_cursor(doc, {}, mp::framing::single, false).events));
        // Mutations: a flipped byte, a truncation, an inserted byte.
        for (int m = 0; m < 4; ++m) {
            auto mutated = doc;
            switch (g.below(3)) {
                case 0:
                    mutated[g.below(mutated.size())] ^= static_cast<std::byte>(1 + g.below(255));
                    break;
                case 1: mutated.resize(g.below(mutated.size())); break;
                default:
                    mutated.insert(
                        mutated.begin() + static_cast<std::ptrdiff_t>(g.below(mutated.size() + 1)),
                        static_cast<std::byte>(g.next()));
                    break;
            }
            if (!judged_alike(mutated, 1 + g.below(5))) {
                std::println("seed {:x} document {} mutation {}: {}",
                             static_cast<unsigned long long>(seed), i, m,
                             hex_of(mutated).substr(0, 120));
            }
            accepted_mutations += by_cursor(mutated).ec ? 0 : 1;
        }
    }
    // Some mutations stay valid MessagePack; most do not. Both paths ran.
    BOOST_TEST(accepted_mutations > 0);
    BOOST_TEST(accepted_mutations < 4 * count);
}

void streams() {
    // A sequence of random roots reads back root by root with absolute offsets.
    generator g{seed + 1};
    bytes stream;
    std::vector<std::string> expected;
    for (int i = 0; i < 50; ++i) {
        bytes doc;
        mp::append_sink<bytes> const sink(doc);
        enc e(sink);
        value(e, g, 0);
        auto const t = by_cursor(doc, mp::parse_options(), mp::framing::single, false);
        expected.insert(expected.end(), t.events.begin(), t.events.end());
        stream.insert(stream.end(), doc.begin(), doc.end());
    }
    auto const all = by_cursor(stream, mp::parse_options(), mp::framing::sequence, false);
    BOOST_TEST(!all.ec);
    BOOST_TEST(all.events == expected);
}

}  // namespace

int main() {
    random_documents();
    streams();
    return boost::report_errors();
}
