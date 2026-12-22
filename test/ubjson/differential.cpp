// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Differential and property tests over deterministic random documents.
//
// A generator (std::mt19937_64, seed 20261219) writes random valid documents
// through the encoder, choosing every marker, unsized, counted and optimized
// containers, and no-op bytes, while it records the expected trace. Each
// document is then read by the parser (whole and split at random points),
// the cursor and the views, which must all produce the expected trace. A
// native copy from the cursor back into the encoder reproduces the trace,
// and the exact bytes when the document has no no-op byte.

#include "support.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <print>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace test;
using sink = ub::append_sink<std::string>;
using encoder = ub::encoder<sink>;

constexpr std::uint64_t seed = 20261219;

class generator {
    std::mt19937_64 rng_;
    bool noops_{};

    std::uint64_t pick(std::uint64_t n) { return rng_() % n; }

    bool chance(unsigned percent) { return pick(100) < percent; }

    void maybe_noop(encoder& e) {
        if (noops_ && chance(15)) {
            (void)e.noop();
        }
    }

    std::string text() {
        static constexpr std::array<std::string_view, 8> pieces{
            "a", "Z", "hello", "", "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80", "N[",
        };
        std::string s;
        for (auto n = pick(4); n != 0u; --n) {
            s += pieces[pick(pieces.size())];
        }
        return s;
    }

    std::string number() {
        std::string s;
        if (chance(30)) {
            s += '-';
        }
        if (chance(20)) {
            s += '0';
        } else {
            s += static_cast<char>('1' + pick(9));
            for (auto n = pick(25); n != 0u; --n) {
                s += static_cast<char>('0' + pick(10));
            }
        }
        if (chance(30)) {
            s += '.';
            for (auto n = 1 + pick(5); n != 0u; --n) {
                s += static_cast<char>('0' + pick(10));
            }
        }
        if (chance(20)) {
            s += chance(50) ? 'e' : 'E';
            if (chance(50)) {
                s += chance(50) ? '+' : '-';
            }
            for (auto n = 1 + pick(3); n != 0u; --n) {
                s += static_cast<char>('0' + pick(10));
            }
        }
        return s;
    }

    std::int64_t integer_for(ub::marker m) {
        switch (m) {
            case ub::marker::int8: return static_cast<std::int8_t>(rng_());
            case ub::marker::uint8: return static_cast<std::uint8_t>(rng_());
            case ub::marker::int16: return static_cast<std::int16_t>(rng_());
            case ub::marker::int32: return static_cast<std::int32_t>(rng_());
            default: return static_cast<std::int64_t>(rng_());
        }
    }

    ub::marker any_type(bool containers) {
        static constexpr std::array<ub::marker, 15> all{
            ub::marker::null,    ub::marker::boolean_true,   ub::marker::boolean_false,
            ub::marker::int8,    ub::marker::uint8,          ub::marker::int16,
            ub::marker::int32,   ub::marker::int64,          ub::marker::float32,
            ub::marker::float64, ub::marker::high_precision, ub::marker::character,
            ub::marker::string,  ub::marker::array_begin,    ub::marker::object_begin,
        };
        return all[pick(containers ? all.size() : all.size() - 2)];
    }

public:
    explicit generator(std::uint64_t s) : rng_(s) {}

    /** Write one value of type m (any type when none) and record its tokens. */
    // The recursion is bounded by depth, which every container decreases.
    // NOLINTNEXTLINE(misc-no-recursion)
    void value(encoder& e, trace_builder& t, int depth, ub::marker m = ub::marker::none) {
        if (m == ub::marker::none) {
            m = any_type(depth > 0);
        }
        switch (m) {
            case ub::marker::null:
                (void)e.null();
                t.add("Z");
                return;
            case ub::marker::boolean_true:
            case ub::marker::boolean_false:
                (void)e.boolean(m == ub::marker::boolean_true);
                t.add(m == ub::marker::boolean_true ? "T" : "F");
                return;
            case ub::marker::int8:
            case ub::marker::uint8:
            case ub::marker::int16:
            case ub::marker::int32:
            case ub::marker::int64: {
                auto const v = integer_for(m);
                (void)e.integer(v, m);
                t.add(std::string(1, marker_char(m)) + std::to_string(v));
                return;
            }
            case ub::marker::float32: {
                auto const bits = static_cast<std::uint32_t>(rng_());
                (void)e.floating(32, bits);
                t.add(bits_token(m, bits));
                return;
            }
            case ub::marker::float64: {
                auto const bits = rng_();
                (void)e.floating(64, bits);
                t.add(bits_token(m, bits));
                return;
            }
            case ub::marker::high_precision: {
                auto const s = number();
                (void)e.high_precision(s);
                t.add("H" + quote(s));
                return;
            }
            case ub::marker::character: {
                auto const c = static_cast<char>(pick(128));
                (void)e.character(c);
                t.add("C" + std::to_string(static_cast<unsigned char>(c)));
                return;
            }
            case ub::marker::string: {
                auto const s = text();
                (void)e.string(s);
                t.add("S" + quote(s));
                return;
            }
            default: container(e, t, depth, m == ub::marker::object_begin); return;
        }
    }

    // The recursion is bounded by depth, which every container decreases.
    // NOLINTNEXTLINE(misc-no-recursion)
    void container(encoder& e, trace_builder& t, int depth, bool object) {
        auto const n = depth <= 0 ? 0 : pick(9);
        int const form = static_cast<int>(pick(3));  // unsized, counted, optimized
        ub::container_header h;
        if (form >= 1) {
            h.count = n;
        }
        if (form == 2) {
            h.type = any_type(depth > 1);
        }
        object ? (void)e.begin_object(h) : (void)e.begin_array(h);
        t.add(container_token(object ? '{' : '[', h.count, h.type));
        for (std::uint64_t i = 0; i < n; ++i) {
            if (h.type == ub::marker::none) {
                maybe_noop(e);
            }
            if (object) {
                auto const k = text();
                (void)e.key(k);
                t.add("K" + quote(k));
                if (h.type == ub::marker::none) {
                    maybe_noop(e);
                }
            }
            value(e, t, depth - 1, h.type);
        }
        // A counted container ends with its last element: no no-op after it.
        if (!h.count) {
            maybe_noop(e);
        }
        object ? (void)e.end_object() : (void)e.end_array();
        t.add(object ? "}" : "]");
    }

    static std::string container_token(char open, std::optional<std::uint64_t> n, ub::marker m) {
        return test::container(open, n, m);
    }

    /** A complete document, with or without no-op bytes. */
    std::string document(trace_builder& t, bool noops) {
        noops_ = noops;
        std::string out;
        ub::encode_options o;
        o.non_finite = ub::non_finite::preserve;
        encoder e{sink(out), o};
        if (noops_ && chance(30)) {
            (void)e.noop();
        }
        value(e, t, static_cast<int>(2 + pick(4)),
              chance(80) ? ub::marker::object_begin : ub::marker::none);
        if (noops_ && chance(30)) {
            (void)e.noop();
        }
        BOOST_TEST(!e.error());
        BOOST_TEST(e.done());
        return out;
    }

    std::size_t split(std::size_t n) { return (n != 0u) ? pick(n + 1) : 0; }
};

/** Copy every cursor event into an encoder with its exact marker and header. */
std::string copy(ub::byte_view in) {
    std::string out;
    ub::encode_options o;
    o.non_finite = ub::non_finite::preserve;
    encoder e{sink(out), o};
    ub::cursor c(in);
    code ec;
    while (!c.done()) {
        auto const& ev = c.current();
        auto const header = ub::container_header{
            .count = ev.counted ? std::optional<std::uint64_t>(ev.length) : std::nullopt,
            .type = ev.element_type,
        };
        switch (ev.kind) {
            case ub::event_kind::null: (void)e.null(); break;
            case ub::event_kind::boolean: (void)e.boolean(ev.integer != 0); break;
            case ub::event_kind::integer: (void)e.integer(ev.integer, ev.type); break;
            case ub::event_kind::floating:
                (void)e.floating(ev.type == ub::marker::float32 ? 32 : 64, ev.bits);
                break;
            case ub::event_kind::character: (void)e.character(static_cast<char>(ev.integer)); break;
            case ub::event_kind::string: (void)e.string(ub::as_text(ev.data)); break;
            case ub::event_kind::high_precision:
                (void)e.high_precision(ub::as_text(ev.data));
                break;
            case ub::event_kind::key: (void)e.key(ub::as_text(ev.data)); break;
            case ub::event_kind::array_begin: (void)e.begin_array(header); break;
            case ub::event_kind::object_begin: (void)e.begin_object(header); break;
            case ub::event_kind::array_end: (void)e.end_array(); break;
            case ub::event_kind::object_end: (void)e.end_object(); break;
            case ub::event_kind::noop: (void)e.noop(); break;
        }
        c.next(ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(!e.error());
    BOOST_TEST(e.done());
    return out;
}

void round_trips() {
    generator g(seed);
    std::size_t bytes_total = 0;
    for (int i = 0; i < 3000; ++i) {
        trace_builder expected;
        bool const noops = i % 2 == 1;
        auto const doc = g.document(expected, noops);
        auto const in = ub::as_bytes(doc);
        bytes_total += in.size();
        auto const p = parse_whole(in);
        auto const k = cursor_whole(in);
        auto const v = view_whole(in);
        bool ok = BOOST_TEST(!p.error && !k.error && !v.error);
        ok = BOOST_TEST_EQ(p.trace, expected.str()) && ok;
        ok = BOOST_TEST_EQ(k.trace, expected.str()) && ok;
        ok = BOOST_TEST_EQ(v.trace, expected.str()) && ok;
        // The same events whatever the fragmentation.
        auto const cut = g.split(in.size());
        parser split(ub::parse_options{});
        code ec;
        auto const n = split.write_some(true, in.first(cut), ec);
        // An unfinished root consumes all it is given; a finished one stops at its end.
        ok = BOOST_TEST(!ec && (n == cut || split.done())) && ok;
        if (!split.done()) {
            split.write_some(false, in.subspan(cut), ec);
        }
        ok = BOOST_TEST(!ec && split.done()) && ok;
        ok = BOOST_TEST_EQ(split.handler().t.str(), expected.str()) && ok;
        // A native copy is lossless: the same trace, and the same bytes without no-ops.
        auto const again = copy(in);
        ok = BOOST_TEST_EQ(cursor_whole(ub::as_bytes(again)).trace, expected.str()) && ok;
        if (!noops) {
            ok = BOOST_TEST(again == doc) && ok;
        }
        if (!ok) {
            std::println("seed {} document {}: {}", static_cast<unsigned long long>(seed), i,
                         to_hex(in));
            return;
        }
    }
    std::println("seed {}: 3000 documents, {} bytes", static_cast<unsigned long long>(seed),
                 bytes_total);
    BOOST_TEST(bytes_total > 100000);
}

}  // namespace

int main() {
    round_trips();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
