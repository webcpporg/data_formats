// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The validating encoder: every operation, the canonical (minimal) markers,
// optimized containers, misuse refused without repair, first-error
// retention, reset, budgets and sinks. Every accepted output is parsed back.

#include "support.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <print>
#include <string>
#include <vector>

namespace {

using namespace test;
using sink = ub::append_sink<std::string>;
using encoder = ub::encoder<sink>;

struct session {
    std::string out;
    encoder e;

    explicit session(ub::encode_options const& o = {}) : e(sink(out), o) {}

    [[nodiscard]] std::string bytes() const { return to_hex(ub::as_bytes(out)); }

    [[nodiscard]] std::string trace() const { return cursor_whole(ub::as_bytes(out)).trace; }
};

/** Encode with one callable and return the hexadecimal output, checking success. */
std::string encode(std::function<void(encoder&)> const& f, ub::encode_options const& o = {}) {
    session s(o);
    f(s.e);
    BOOST_TEST(!s.e.error());
    BOOST_TEST(s.e.done());
    BOOST_TEST_EQ(s.e.bytes_written(), s.out.size());
    // Whatever the encoder accepts, the decoder accepts with the same structure.
    auto const back = cursor_whole(ub::as_bytes(s.out));
    BOOST_TEST(!back.error);
    return s.bytes();
}

void scalars() {
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.null(); }), "5a");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.boolean(true); }), "54");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.boolean(false); }), "46");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.character('a'); }), "43 61");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.string(""); }), "53 55 00");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.string("hello"); }), "53 55 05 68 65 6c 6c 6f");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.high_precision("-1.93E+190"); }),
                  "48 55 0a 2d 31 2e 39 33 45 2b 31 39 30");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.float32(1.0f); }), "64 3f 80 00 00");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.float64(0.1); }), "44 3f b9 99 99 99 99 99 9a");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.float64(-0.0); }), "44 80 00 00 00 00 00 00 00");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.floating(32, 0x40490fdbu); }), "64 40 49 0f db");
    // A long string takes a wider length marker.
    std::string const text(300, 'x');
    auto const long_text = encode([&](auto& e) { (void)e.string(text); });
    BOOST_TEST_EQ(long_text.substr(0, 11), "53 49 01 2c");
}

void minimal_integers() {
    struct row {
        std::int64_t value;
        char const* bytes;
    };

    for (auto const& r : std::vector<row>{
             {.value = 0, .bytes = "55 00"},
             {.value = 127, .bytes = "55 7f"},
             {.value = 128, .bytes = "55 80"},
             {.value = 255, .bytes = "55 ff"},
             {.value = -1, .bytes = "69 ff"},
             {.value = -128, .bytes = "69 80"},
             {.value = 256, .bytes = "49 01 00"},
             {.value = 32767, .bytes = "49 7f ff"},
             {.value = -129, .bytes = "49 ff 7f"},
             {.value = -32768, .bytes = "49 80 00"},
             {.value = 32768, .bytes = "6c 00 00 80 00"},
             {.value = -32769, .bytes = "6c ff ff 7f ff"},
             {.value = 2147483648LL, .bytes = "4c 00 00 00 00 80 00 00 00"},
             {.value = -2147483649LL, .bytes = "4c ff ff ff ff 7f ff ff ff"},
             {
                 // The parentheses keep windows.h's min macro out.
                 // NOLINTNEXTLINE(readability-redundant-parentheses)
                 .value = (std::numeric_limits<std::int64_t>::min)(),
                 .bytes = "4c 80 00 00 00 00 00 00 00",
             },
         }) {
        BOOST_TEST_EQ(encode([&](auto& e) { (void)e.integer(r.value); }), r.bytes);
    }
    // Unsigned values above the int64 range are written exactly as H.
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.integer(std::uint64_t{9223372036854775808ULL}); }),
                  "48 55 13 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 30 38");
    BOOST_TEST_EQ(
        encode([](auto& e) { (void)e.integer((std::numeric_limits<std::uint64_t>::max)()); }),
        "48 55 14 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 35");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.integer(std::uint64_t{5}); }), "55 05");
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.integer(std::int8_t{-3}); }), "69 fd");
    // An explicit marker re-encodes exactly, and must hold the value.
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.integer(5, ub::marker::int64); }),
                  "4c 00 00 00 00 00 00 00 05");
    session s;
    BOOST_TEST(s.e.integer(300, ub::marker::uint8).error() == ub::errc::integer_overflow);
    session t;
    BOOST_TEST(t.e.integer(1, ub::marker::float32).error() == ub::errc::invalid_argument);
}

void containers() {
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array();
                      (void)e.integer(1);
                      (void)e.integer(2);
                      (void)e.end_array();
                  }),
                  "5b 55 01 55 02 5d");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({2});
                      (void)e.integer(1);
                      (void)e.integer(2);
                      (void)e.end_array();
                  }),
                  "5b 23 55 02 55 01 55 02");
    // The mission fixture: the typed counted uint8 array [1,2].
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({2, ub::marker::uint8});
                      (void)e.integer(1);
                      (void)e.integer(2);
                      (void)e.end_array();
                  }),
                  "5b 24 55 23 55 02 01 02");
    BOOST_TEST_EQ(encode([](auto& e) {
                      std::array<std::byte, 2> const b{std::byte{1}, std::byte{2}};
                      (void)e.uint8_array(b);
                  }),
                  "5b 24 55 23 55 02 01 02");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_object();
                      (void)e.key("a");
                      (void)e.integer(1);
                      (void)e.end_object();
                  }),
                  "7b 55 01 61 55 01 7d");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_object({1});
                      (void)e.key("a");
                      (void)e.integer(1);
                      (void)e.end_object();
                  }),
                  "7b 23 55 01 55 01 61 55 01");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_object({1, ub::marker::uint8});
                      (void)e.key("a");
                      (void)e.integer(1);
                      (void)e.end_object();
                  }),
                  "7b 24 55 23 55 01 55 01 61 01");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({0});
                      (void)e.end_array();
                  }),
                  "5b 23 55 00");
    // Every optimized element type, written without markers.
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({3, ub::marker::boolean_false});
                      for (int i = 0; i < 3; ++i) {
                          (void)e.boolean(false);
                      }
                      (void)e.end_array();
                  }),
                  "5b 24 46 23 55 03");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_object({2, ub::marker::null});
                      (void)e.key("a");
                      (void)e.null();
                      (void)e.key("b");
                      (void)e.null();
                      (void)e.end_object();
                  }),
                  "7b 24 5a 23 55 02 55 01 61 55 01 62");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({2, ub::marker::int16});
                      (void)e.integer(256);
                      (void)e.integer(-256);
                      (void)e.end_array();
                  }),
                  "5b 24 49 23 55 02 01 00 ff 00");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({2, ub::marker::string});
                      (void)e.string("a");
                      (void)e.string("");
                      (void)e.end_array();
                  }),
                  "5b 24 53 23 55 02 55 01 61 55 00");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({1, ub::marker::high_precision});
                      (void)e.high_precision("0");
                      (void)e.end_array();
                  }),
                  "5b 24 48 23 55 01 55 01 30");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({2, ub::marker::character});
                      (void)e.character('a');
                      (void)e.character('b');
                      (void)e.end_array();
                  }),
                  "5b 24 43 23 55 02 61 62");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({1, ub::marker::float64});
                      (void)e.float64(1.0);
                      (void)e.end_array();
                  }),
                  "5b 24 44 23 55 01 3f f0 00 00 00 00 00 00");
    // Optimized containers of containers omit the inner opening marker.
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({2, ub::marker::array_begin});
                      (void)e.begin_array({1});
                      (void)e.integer(5);
                      (void)e.end_array();
                      (void)e.begin_array();
                      (void)e.end_array();
                      (void)e.end_array();
                  }),
                  "5b 24 5b 23 55 02 23 55 01 55 05 5d");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({1, ub::marker::array_begin});
                      std::array<std::byte, 2> const b{std::byte{1}, std::byte{2}};
                      (void)e.uint8_array(b);
                      (void)e.end_array();
                  }),
                  "5b 24 5b 23 55 01 24 55 23 55 02 01 02");
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({1, ub::marker::object_begin});
                      (void)e.begin_object();
                      (void)e.key("a");
                      (void)e.boolean(true);
                      (void)e.end_object();
                      (void)e.end_array();
                  }),
                  "5b 24 7b 23 55 01 55 01 61 54 7d");
}

void noops() {
    // Keep-alive bytes where decoders skip them.
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.noop();
                      (void)e.begin_object();
                      (void)e.noop();
                      (void)e.key("a");
                      (void)e.noop();
                      (void)e.boolean(true);
                      (void)e.end_object();
                      (void)e.noop();
                  }),
                  "4e 7b 4e 55 01 61 4e 54 7d 4e");
    session s;
    (void)s.e.begin_array({.count = 1, .type = ub::marker::uint8});
    BOOST_TEST(s.e.noop().error() == ub::errc::invalid_state);
    // Before an element of a counted container, a no-op is skipped by decoders;
    // after the last one it would land in the parent.
    BOOST_TEST_EQ(encode([](auto& e) {
                      (void)e.begin_array({1});
                      (void)e.noop();
                      (void)e.null();
                      (void)e.end_array();
                  }),
                  "5b 23 55 01 4e 5a");
    session c;
    (void)c.e.begin_object({.count = 1, .type = ub::marker::array_begin});
    (void)c.e.key("a");
    (void)c.e.begin_array({.count = 0});
    BOOST_TEST(c.e.noop().error() == ub::errc::invalid_state);
    session d;
    (void)d.e.begin_array({.count = 1});
    (void)d.e.null();
    BOOST_TEST(d.e.noop().error() == ub::errc::invalid_state);
}

/** One misuse: run the preamble, then expect the failing call's error. */
template <class F, class G>
void misuse(F const& preamble, G const& failing, ub::errc why) {
    session s;
    preamble(s.e);
    BOOST_TEST(!s.e.error());
    auto const before = s.out;
    auto const r = failing(s.e);
    if (!BOOST_TEST(r.error() == why)) {
        std::println("got {}", r.error().message());
    }
    // Nothing is written by a refused call, and the error is kept.
    BOOST_TEST_EQ(s.out, before);
    BOOST_TEST(s.e.error() == why);
    BOOST_TEST(s.e.null().error() == why);
    BOOST_TEST(s.e.end_array().error() == why);
    BOOST_TEST_EQ(s.out, before);
    // A reset forgets the failure and the root.
    s.e.reset();
    BOOST_TEST(!s.e.error());
    BOOST_TEST(s.e.null().has_value());
    BOOST_TEST(s.e.done());
}

void misuses() {
    auto const nothing = [](encoder&) {};
    auto const in_object = [](encoder& e) { (void)e.begin_object(); };
    auto const in_array = [](encoder& e) { (void)e.begin_array(); };
    using ub::errc;
    misuse(nothing, [](encoder& e) { return e.key("a"); }, errc::unexpected_key);
    misuse(in_array, [](encoder& e) { return e.key("a"); }, errc::unexpected_key);
    misuse([](encoder& e) { (void)e.begin_object(), (void)e.key("a"); },
           [](encoder& e) { return e.key("b"); }, errc::unexpected_key);
    misuse(in_object, [](encoder& e) { return e.integer(1); }, errc::key_expected);
    misuse(in_object, [](encoder& e) { return e.end_array(); }, errc::unexpected_close);
    misuse(in_array, [](encoder& e) { return e.end_object(); }, errc::unexpected_close);
    misuse(nothing, [](encoder& e) { return e.end_array(); }, errc::unexpected_close);
    misuse([](encoder& e) { (void)e.begin_object(), (void)e.key("a"); },
           [](encoder& e) { return e.end_object(); }, errc::missing_value);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2}), (void)e.null(); },
           [](encoder& e) { return e.end_array(); }, errc::count_mismatch);
    misuse([](encoder& e) { (void)e.begin_array({.count = 1}), (void)e.null(); },
           [](encoder& e) { return e.null(); }, errc::count_mismatch);
    misuse([](encoder& e) { (void)e.begin_object({.count = 0}); },
           [](encoder& e) { return e.key("a"); }, errc::count_mismatch);
    misuse([](encoder& e) { (void)e.null(); }, [](encoder& e) { return e.null(); },
           errc::trailing_data);
    misuse([](encoder& e) { (void)e.begin_array(), (void)e.end_array(); },
           [](encoder& e) { return e.begin_array(); }, errc::trailing_data);
    misuse(
        nothing,
        [](encoder& e) {
            return e.begin_array({.count = std::nullopt, .type = ub::marker::uint8});
        },
        errc::missing_count);
    misuse(
        nothing, [](encoder& e) { return e.begin_array({.count = 1, .type = ub::marker::noop}); },
        errc::invalid_container_type);
    misuse(
        nothing,
        [](encoder& e) { return e.begin_object({.count = 1, .type = ub::marker::array_end}); },
        errc::invalid_container_type);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2, .type = ub::marker::uint8}); },
           [](encoder& e) { return e.integer(256); }, errc::integer_overflow);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2, .type = ub::marker::uint8}); },
           [](encoder& e) { return e.integer(std::uint64_t{1} << 63U); }, errc::integer_overflow);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2, .type = ub::marker::uint8}); },
           [](encoder& e) { return e.string("x"); }, errc::type_mismatch);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2, .type = ub::marker::boolean_true}); },
           [](encoder& e) { return e.boolean(false); }, errc::type_mismatch);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2, .type = ub::marker::float32}); },
           [](encoder& e) { return e.float64(1.0); }, errc::type_mismatch);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2, .type = ub::marker::int8}); },
           [](encoder& e) { return e.integer(1, ub::marker::uint8); }, errc::type_mismatch);
    misuse([](encoder& e) { (void)e.begin_array({.count = 2, .type = ub::marker::array_begin}); },
           [](encoder& e) { return e.begin_object(); }, errc::type_mismatch);
    misuse(nothing, [](encoder& e) { return e.string("\xff"); }, errc::invalid_utf8);
    misuse(in_object, [](encoder& e) { return e.key("\xc0\x80"); }, errc::invalid_utf8);
    misuse(nothing, [](encoder& e) { return e.high_precision("01"); }, errc::invalid_number);
    misuse(nothing, [](encoder& e) { return e.high_precision(""); }, errc::invalid_number);
    misuse(nothing, [](encoder& e) { return e.high_precision("NaN"); }, errc::invalid_number);
    misuse(nothing, [](encoder& e) { return e.character('\x80'); }, errc::invalid_char);
    misuse(nothing, [](encoder& e) { return e.floating(16, 0); }, errc::invalid_argument);
    misuse(
        nothing, [](encoder& e) { return e.float64(std::numeric_limits<double>::infinity()); },
        errc::unsupported_value);
    misuse(nothing, [](encoder& e) { return e.float32(std::nanf("")); }, errc::unsupported_value);
}

void unclosed() {
    session k;
    BOOST_TEST(!k.e.expects_key());
    (void)k.e.begin_object();
    BOOST_TEST(k.e.expects_key());
    (void)k.e.key("a");
    BOOST_TEST(!k.e.expects_key());
    (void)k.e.begin_array();
    BOOST_TEST(!k.e.expects_key());
    (void)k.e.end_array();
    BOOST_TEST(k.e.expects_key());
    session s;
    (void)s.e.begin_array();
    (void)s.e.null();
    BOOST_TEST(!s.e.done());
    BOOST_TEST_EQ(s.e.depth(), 1u);
    (void)s.e.end_array();
    BOOST_TEST(s.e.done());
    BOOST_TEST_EQ(s.e.depth(), 0u);
}

void non_finite_policies() {
    ub::encode_options keep;
    keep.non_finite = ub::non_finite::preserve;
    BOOST_TEST_EQ(
        encode([](auto& e) { (void)e.float32(std::numeric_limits<float>::infinity()); }, keep),
        "64 7f 80 00 00");
    ub::encode_options as_null;
    as_null.non_finite = ub::non_finite::null;
    BOOST_TEST_EQ(
        encode([](auto& e) { (void)e.float64(-std::numeric_limits<double>::infinity()); }, as_null),
        "5a");
    BOOST_TEST_EQ(encode(
                      [](auto& e) {
                          (void)e.begin_array({1, ub::marker::null});
                          (void)e.float64(std::nan(""));
                          (void)e.end_array();
                      },
                      as_null),
                  "5b 24 5a 23 55 01");
    session s(as_null);
    (void)s.e.begin_array({.count = 1, .type = ub::marker::float64});
    BOOST_TEST(s.e.float64(std::nan("")).error() == ub::errc::unsupported_value);
}

// Sweep all remaining capacities up to an exact fit, including the case
// where only the header fits. A failed operation preserves earlier calls.
void span_boundaries(bytes const& expected, bool key, auto send) {
    std::size_t const prefix = key ? 1u : 0u;
    for (auto capacity = prefix; capacity <= expected.size(); ++capacity) {
        bytes storage(capacity, std::byte{0xcc});
        ub::encoder writer{ub::span_sink(storage)};
        if (key) {
            BOOST_TEST(writer.begin_object().has_value());
        }
        auto const result = send(writer);
        auto const fits = capacity == expected.size();
        auto const accepted = fits ? expected.size() : prefix;
        if (fits) {
            BOOST_TEST(result.has_value());
            BOOST_TEST(!writer.error());
        } else {
            auto const ec = webcpp::wire::errc::insufficient_buffer;
            BOOST_TEST(result.error() == ec);
            BOOST_TEST(writer.error() == ec);
            BOOST_TEST(writer.null().error() == ec);
        }
        BOOST_TEST_EQ(writer.bytes_written(), accepted);
        BOOST_TEST_EQ(writer.sink().position(), accepted);
        BOOST_TEST_EQ(to_hex(writer.sink().written()),
                      to_hex(ub::byte_view(expected).first(accepted)));
        BOOST_TEST_EQ(writer.done(), fits && !key);
        BOOST_TEST_EQ(writer.expects_key(), key && !fits);
        for (auto i = accepted; i < capacity; ++i) {
            BOOST_TEST(storage[i] == std::byte{0xcc});
        }
        writer.reset();
        BOOST_TEST(!writer.error());
        BOOST_TEST(!writer.done());
        BOOST_TEST_EQ(writer.depth(), 0u);
        BOOST_TEST_EQ(writer.bytes_written(), 0u);
        BOOST_TEST_EQ(writer.sink().position(), accepted);
        if (accepted < capacity) {
            BOOST_TEST(writer.null().has_value());
            BOOST_TEST(writer.done());
            BOOST_TEST_EQ(writer.bytes_written(), 1u);
            BOOST_TEST_EQ(writer.sink().position(), accepted + 1);
            BOOST_TEST(storage[accepted] == std::byte{0x5a});
        }
    }
}

void atomic_span_writes() {
    span_boundaries(hex("53 55 03 61 62 63"), false, [](auto& w) { return w.string("abc"); });
    span_boundaries(hex("48 55 03 31 32 33"), false,
                    [](auto& w) { return w.high_precision("123"); });
    auto const data = hex("00 fe 7f");
    span_boundaries(hex("5b 24 55 23 55 03 00 fe 7f"), false,
                    [&](auto& w) { return w.uint8_array(data); });
    span_boundaries(hex("7b 55 03 61 62 63"), true, [](auto& w) { return w.key("abc"); });

    // The root budget takes precedence over the sink limit.
    std::array<std::byte, 3> storage{};
    ub::encoder limited{ub::span_sink(storage), {.max_output_size = 5}};
    BOOST_TEST(limited.string("abc").error() == ub::errc::output_limit_exceeded);
    BOOST_TEST_EQ(limited.sink().position(), 0u);
    BOOST_TEST_EQ(limited.bytes_written(), 0u);
}

void budgets_and_sinks() {
    ub::encode_options deep;
    deep.max_depth = 1;
    session d(deep);
    (void)d.e.begin_array();
    BOOST_TEST(d.e.begin_array().error() == ub::errc::depth_limit_exceeded);
    session b(deep);
    (void)b.e.begin_array();
    std::array<std::byte, 1> one{};
    BOOST_TEST(b.e.uint8_array(one).error() == ub::errc::depth_limit_exceeded);
    ub::encode_options small;
    small.max_output_size = 4;
    session o(small);
    BOOST_TEST(o.e.string("a").has_value());
    BOOST_TEST_EQ(o.out.size(), 4u);
    session p(small);
    BOOST_TEST(p.e.string("ab").error() == ub::errc::output_limit_exceeded);
    BOOST_TEST(p.out.empty());
    // A counting sink sizes the output exactly.
    ub::encoder<ub::count_sink> count{ub::count_sink{}};
    (void)count.begin_array({.count = 2, .type = ub::marker::uint8});
    (void)count.integer(1);
    (void)count.integer(2);
    (void)count.end_array();
    BOOST_TEST_EQ(count.sink().position(), 8u);
    // A packet sink borrows payload instead of copying it.
    webcpp::wire::packet packet;
    ub::encoder<ub::packet_sink> lend{ub::packet_sink{&packet}};
    std::string const text(100, 'q');
    (void)lend.string(text);
    std::array<std::byte, 128> drained{};
    auto const n = packet.copy_into(drained);
    BOOST_TEST_EQ(n, 103u);
    BOOST_TEST(std::to_integer<char>(drained[102]) == 'q');
}

void round_trip_of_every_construct() {
    session s;
    auto& e = s.e;
    (void)e.begin_object();
    (void)e.key("n");
    (void)e.null();
    (void)e.key("b");
    (void)e.boolean(true);
    (void)e.key("i");
    (void)e.integer(-300);
    (void)e.key("f");
    (void)e.float32(0.5f);
    (void)e.key("h");
    (void)e.high_precision("1.5e300");
    (void)e.key("c");
    (void)e.character('z');
    (void)e.key("s");
    (void)e.string("\xc3\xa9");
    (void)e.key("a");
    (void)e.begin_array({.count = 2, .type = ub::marker::array_begin});
    (void)e.begin_array();
    (void)e.end_array();
    (void)e.begin_array({.count = 1});
    (void)e.integer(std::uint64_t{18446744073709551615ULL});
    (void)e.end_array();
    (void)e.end_array();
    (void)e.end_object();
    BOOST_TEST(s.e.done());
    BOOST_TEST(!s.e.error());
    BOOST_TEST_EQ(
        s.trace(),
        "{ K\"n\" Z K\"b\" T K\"i\" I-300 K\"f\" d3f000000 K\"h\" H\"1.5e300\" K\"c\" "
        "C122 K\"s\" S\"\\xc3\\xa9\" K\"a\" [$[#2 [ ] [#1 H\"18446744073709551615\" ] ] }");
}

/** Encoder rows of the jsoncons 1.10.0 comparison (spec-ubjson section 12). */
void jsoncons_differences() {
    // J16: a string is validated before anything is written.
    session bad;
    BOOST_TEST(bad.e.string("\xff").error() == ub::errc::invalid_utf8);
    BOOST_TEST(bad.out.empty());
    // J17: an unsigned value above the int64 range is written as H, never dropped.
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.integer(std::uint64_t{1} << 63U); }).substr(0, 8),
                  "48 55 13");
    // J18: infinity and NaN are refused by default, never written silently.
    session inf;
    BOOST_TEST(inf.e.float32(std::numeric_limits<float>::infinity()).error() ==
               ub::errc::unsupported_value);
    // J19: a double keeps D even when float32 would hold it; jsoncons narrows to d.
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.float64(1.0); }), "44 3f f0 00 00 00 00 00 00");
    // J20: minimal integer markers, as jsoncons: U for 0 to 255, i for -128 to -1.
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.integer(200); }), "55 c8");
    // J21: the container form is the caller's: unsized unless a count is declared.
    BOOST_TEST_EQ(encode([](auto& e) { (void)e.begin_array(), (void)e.end_array(); }), "5b 5d");
}

}  // namespace

int main() {
    scalars();
    minimal_integers();
    containers();
    noops();
    misuses();
    unclosed();
    non_finite_policies();
    atomic_span_writes();
    budgets_and_sinks();
    round_trip_of_every_construct();
    jsoncons_differences();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
