// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The validating encoder: every operation, minimal and requested widths,
// misuse, first-error retention, reset, budgets, sinks, compatibility mode,
// UTF-8 checks, the deterministic profile, and lossless event copies.

#include "support/bookkeeping.hpp"
#include "support/common.hpp"

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace test;
using enc = mp::encoder<mp::append_sink<bytes>>;

template <class F>
std::string written(F&& f, mp::encode_options const& options = {}) {
    return hex_of(encode(
        [&](enc& e) {
            f(e);
            BOOST_TEST(e.finish().has_value());
        },
        options));
}

template <class F>
error_code failure(F&& f, mp::encode_options const& options = {}) {
    error_code ec;
    encode(
        [&](enc& e) {
            f(e);
            ec = e.error();
        },
        options);
    return ec;
}

void fixtures() {
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_map(1);
                      (void)e.str("a");
                      (void)e.integer(42);
                      (void)e.end_map();
                  }),
                  "81a1612a");
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_map(2);
                      (void)e.str("name");
                      (void)e.str("demo");
                      (void)e.str("length");
                      (void)e.integer(std::uint64_t{42});
                      (void)e.end_map();
                  }),
                  "82a46e616d65a464656d6fa66c656e6774682a");
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_map(2);
                      (void)e.str("compact");
                      (void)e.boolean(true);
                      (void)e.str("schema");
                      (void)e.integer(0);
                      (void)e.end_map();
                  }),
                  "82a7636f6d70616374c3a6736368656d6100");
}

void integers() {
    struct row {
        long long value;
        std::string_view bytes;
    };

    for (auto const& r : std::vector<row>{
             {.value = 0, .bytes = "00"},
             {.value = 1, .bytes = "01"},
             {.value = 127, .bytes = "7f"},
             {.value = 128, .bytes = "cc80"},
             {.value = 255, .bytes = "ccff"},
             {.value = 256, .bytes = "cd0100"},
             {.value = 32767, .bytes = "cd7fff"},
             {.value = 65535, .bytes = "cdffff"},
             {.value = 65536, .bytes = "ce00010000"},
             {.value = 2147483647, .bytes = "ce7fffffff"},
             {.value = 4294967295LL, .bytes = "ceffffffff"},
             {.value = 4294967296LL, .bytes = "cf0000000100000000"},
             {.value = INT64_MAX, .bytes = "cf7fffffffffffffff"},
             {.value = -1, .bytes = "ff"},
             {.value = -32, .bytes = "e0"},
             {.value = -33, .bytes = "d0df"},
             {.value = -128, .bytes = "d080"},
             {.value = -129, .bytes = "d1ff7f"},
             {.value = -32768, .bytes = "d18000"},
             {.value = -32769, .bytes = "d2ffff7fff"},
             {.value = -2147483648LL, .bytes = "d280000000"},
             {.value = -2147483649LL, .bytes = "d3ffffffff7fffffff"},
             {.value = INT64_MIN, .bytes = "d38000000000000000"},
         }) {
        BOOST_TEST_EQ(written([&](enc& e) { (void)e.integer(r.value); }), r.bytes);
    }
    BOOST_TEST_EQ(written([](enc& e) { (void)e.integer(std::uint64_t{1} << 63u); }),
                  "cf8000000000000000");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.integer(UINT64_MAX); }), "cfffffffffffffffff");
    // The encoding depends on the value only, not on the source type.
    BOOST_TEST_EQ(written([](enc& e) { (void)e.integer(std::int64_t{5}); }), "05");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.integer(static_cast<signed char>(-1)); }), "ff");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.integer(static_cast<unsigned short>(300)); }),
                  "cd012c");

    // Requested widths.
    struct width_row {
        long long value;
        mp::format f;
        std::string_view bytes;
    };

    for (auto const& r : std::vector<width_row>{
             {.value = 0, .f = mp::format::uint8, .bytes = "cc00"},
             {.value = 0, .f = mp::format::uint64, .bytes = "cf0000000000000000"},
             {.value = 0, .f = mp::format::int8, .bytes = "d000"},
             {.value = -1, .f = mp::format::int64, .bytes = "d3ffffffffffffffff"},
             {.value = 127, .f = mp::format::uint8, .bytes = "cc7f"},
             {.value = 255, .f = mp::format::uint16, .bytes = "cd00ff"},
             {.value = 5, .f = mp::format::int8, .bytes = "d005"},
             {.value = 128, .f = mp::format::int16, .bytes = "d10080"},
             {.value = -32, .f = mp::format::int8, .bytes = "d0e0"},
             {.value = -128, .f = mp::format::int16, .bytes = "d1ff80"},
             {.value = 7, .f = mp::format::positive_fixint, .bytes = "07"},
             {.value = -7, .f = mp::format::negative_fixint, .bytes = "f9"},
         }) {
        BOOST_TEST_EQ(written([&](enc& e) { (void)e.integer(r.value, r.f); }), r.bytes);
    }
    for (auto const& r : std::vector<width_row>{
             {.value = 128, .f = mp::format::positive_fixint, .bytes = ""},
             {.value = -33, .f = mp::format::negative_fixint, .bytes = ""},
             {.value = 0, .f = mp::format::negative_fixint, .bytes = ""},
             {.value = 256, .f = mp::format::uint8, .bytes = ""},
             {.value = -1, .f = mp::format::uint64, .bytes = ""},
             {.value = 128, .f = mp::format::int8, .bytes = ""},
             {.value = -129, .f = mp::format::int8, .bytes = ""},
             {.value = 1, .f = mp::format::float32, .bytes = ""},
             {.value = 1, .f = mp::format::fixstr, .bytes = ""},
         }) {
        BOOST_TEST(failure([&](enc& e) { (void)e.integer(r.value, r.f); }) ==
                   mp::errc::invalid_width);
    }
    BOOST_TEST(failure([](enc& e) { (void)e.integer(UINT64_MAX, mp::format::int64); }) ==
               mp::errc::invalid_width);
}

void floats() {
    BOOST_TEST_EQ(written([](enc& e) { (void)e.float32(1.0f); }), "ca3f800000");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.float64(1.0); }), "cb3ff0000000000000");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.float64(-0.0); }), "cb8000000000000000");

    // floating(double) narrows only without loss.
    struct row {
        double value;
        std::string_view bytes;
    };

    for (auto const& r : std::vector<row>{
             {.value = 1.0, .bytes = "ca3f800000"},
             {.value = 1.5, .bytes = "ca3fc00000"},
             {.value = -0.0, .bytes = "ca80000000"},
             {.value = 0.0, .bytes = "ca00000000"},
             {.value = 0.1, .bytes = "cb3fb999999999999a"},
             {.value = std::numbers::pi, .bytes = "cb400921fb54442d18"},
             {.value = 1e300, .bytes = "cb7e37e43c8800759c"},
             {
                 // The parentheses keep <windows.h>'s max macro from expanding.
                 // NOLINTNEXTLINE(readability-redundant-parentheses)
                 .value = static_cast<double>((std::numeric_limits<float>::max)()),
                 .bytes = "ca7f7fffff",
             },
             {.value = std::ldexp(1.0, -149), .bytes = "ca00000001"},
             {.value = std::ldexp(1.0, -150), .bytes = "cb3690000000000000"},
             {.value = std::numeric_limits<double>::infinity(), .bytes = "ca7f800000"},
             {.value = -std::numeric_limits<double>::infinity(), .bytes = "caff800000"},
             {.value = std::bit_cast<double>(0x7ff8000000000000ULL), .bytes = "ca7fc00000"},
             {.value = std::bit_cast<double>(0x7ff0000000000001ULL), .bytes = "cb7ff0000000000001"},
             {.value = std::bit_cast<double>(0xfff8000020000000ULL), .bytes = "caffc00001"},
         }) {
        BOOST_TEST_EQ(written([&](enc& e) { (void)e.floating(r.value); }), r.bytes);
    }
    // Raw bits keep a signaling NaN of either width.
    BOOST_TEST_EQ(written([](enc& e) { (void)e.floating(mp::float_bits{32, 0x7f800001}); }),
                  "ca7f800001");
    BOOST_TEST_EQ(
        written([](enc& e) { (void)e.floating(mp::float_bits{64, 0x7ff0000000000001ULL}); }),
        "cb7ff0000000000001");
    BOOST_TEST(failure([](enc& e) { (void)e.floating(mp::float_bits{16, 0x3c00}); }) ==
               mp::errc::unsupported_value);
    BOOST_TEST(failure([](enc& e) { (void)e.floating(mp::float_bits{32, 1ULL << 32u}); }) ==
               mp::errc::invalid_argument);
}

void sized_families() {
    auto const text = [](std::size_t n) { return std::string(n, 'x'); };
    auto const head_of = [&](std::size_t n, auto op) {
        auto const out = written([&](enc& e) { op(e, n); });
        return out.substr(0, out.size() - (2 * n));
    };
    auto const str = [&](enc& e, std::size_t n) { (void)e.str(text(n)); };
    BOOST_TEST_EQ(head_of(0, str), "a0");
    BOOST_TEST_EQ(head_of(31, str), "bf");
    BOOST_TEST_EQ(head_of(32, str), "d920");
    BOOST_TEST_EQ(head_of(255, str), "d9ff");
    BOOST_TEST_EQ(head_of(256, str), "da0100");
    BOOST_TEST_EQ(head_of(65535, str), "daffff");
    BOOST_TEST_EQ(head_of(65536, str), "db00010000");
    auto const bin = [&](enc& e, std::size_t n) { (void)e.bin(mp::as_bytes(text(n))); };
    BOOST_TEST_EQ(head_of(0, bin), "c400");
    BOOST_TEST_EQ(head_of(255, bin), "c4ff");
    BOOST_TEST_EQ(head_of(256, bin), "c50100");
    BOOST_TEST_EQ(head_of(65535, bin), "c5ffff");
    BOOST_TEST_EQ(head_of(65536, bin), "c600010000");
    auto const ext = [&](enc& e, std::size_t n) { (void)e.ext(1, mp::as_bytes(text(n))); };
    BOOST_TEST_EQ(head_of(0, ext), "c70001");
    BOOST_TEST_EQ(head_of(1, ext), "d401");
    BOOST_TEST_EQ(head_of(2, ext), "d501");
    BOOST_TEST_EQ(head_of(3, ext), "c70301");
    BOOST_TEST_EQ(head_of(4, ext), "d601");
    BOOST_TEST_EQ(head_of(8, ext), "d701");
    BOOST_TEST_EQ(head_of(16, ext), "d801");
    BOOST_TEST_EQ(head_of(17, ext), "c71101");
    BOOST_TEST_EQ(head_of(255, ext), "c7ff01");
    BOOST_TEST_EQ(head_of(256, ext), "c8010001");
    BOOST_TEST_EQ(head_of(65536, ext), "c90001000001");
    // Signed types are written byte for byte.
    BOOST_TEST_EQ(written([](enc& e) { (void)e.ext(-128, mp::as_bytes("a")); }), "d48061");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.ext(127, mp::as_bytes("a")); }), "d47f61");
    // Requested widths.
    BOOST_TEST_EQ(written([](enc& e) { (void)e.str("a", mp::format::str32); }), "db0000000161");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.str("", mp::format::str8); }), "d900");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.bin({}, mp::format::bin32); }), "c600000000");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.ext(1, mp::as_bytes("a"), mp::format::ext8); }),
                  "c7010161");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.ext(1, {}, mp::format::ext32); }), "c90000000001");
    BOOST_TEST(failure([&](enc& e) { (void)e.str(text(32), mp::format::fixstr); }) ==
               mp::errc::invalid_width);
    BOOST_TEST(failure([](enc& e) { (void)e.str("a", mp::format::bin8); }) ==
               mp::errc::invalid_width);
    BOOST_TEST(failure([](enc& e) { (void)e.ext(1, mp::as_bytes("abc"), mp::format::fixext4); }) ==
               mp::errc::invalid_width);
    BOOST_TEST(failure([&](enc& e) { (void)e.bin(mp::as_bytes(text(256)), mp::format::bin8); }) ==
               mp::errc::invalid_width);
}

void containers() {
    auto const array_head = [](std::uint64_t n) {
        auto const out = written([&](enc& e) {
            (void)e.begin_array(n);
            for (std::uint64_t i = 0; i < n; ++i) {
                (void)e.nil();
            }
            (void)e.end_array();
        });
        return out.substr(0, out.size() - (2 * n));
    };
    BOOST_TEST_EQ(array_head(0), "90");
    BOOST_TEST_EQ(array_head(15), "9f");
    BOOST_TEST_EQ(array_head(16), "dc0010");
    BOOST_TEST_EQ(array_head(65535), "dcffff");
    BOOST_TEST_EQ(array_head(65536), "dd00010000");
    auto const map_head = [](std::uint64_t n) {
        auto const out = written([&](enc& e) {
            (void)e.begin_map(n);
            for (std::uint64_t i = 0; i < n; ++i) {
                (void)e.nil();
                (void)e.nil();
            }
            (void)e.end_map();
        });
        return out.substr(0, out.size() - (4 * n));
    };
    BOOST_TEST_EQ(map_head(0), "80");
    BOOST_TEST_EQ(map_head(15), "8f");
    BOOST_TEST_EQ(map_head(16), "de0010");
    BOOST_TEST_EQ(map_head(65536), "df00010000");
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_array(1, mp::format::array32);
                      (void)e.begin_map(0, mp::format::map16);
                      (void)e.end_map();
                      (void)e.end_array();
                  }),
                  "dd00000001de0000");
    BOOST_TEST(failure([](enc& e) { (void)e.begin_array(16, mp::format::fixarray); }) ==
               mp::errc::invalid_width);
    // Keys of any kind.
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_map(3);
                      (void)e.nil();
                      (void)e.integer(1);
                      (void)e.begin_array(1);
                      (void)e.integer(2);
                      (void)e.end_array();
                      (void)e.str("x");
                      (void)e.timestamp(mp::timestamp{1, 0});
                      (void)e.bin(mp::as_bytes("b"));
                      (void)e.end_map();
                  }),
                  "83c0019102a178d6ff00000001c40162");
}

void timestamps() {
    struct row {
        std::int64_t seconds;
        std::uint32_t nanoseconds;
        std::string_view bytes;
    };

    for (auto const& r : std::vector<row>{
             {.seconds = 0, .nanoseconds = 0, .bytes = "d6ff00000000"},
             {.seconds = 1514862245, .nanoseconds = 0, .bytes = "d6ff5a4af6a5"},
             {.seconds = 4294967295, .nanoseconds = 0, .bytes = "d6ffffffffff"},
             {.seconds = 4294967296, .nanoseconds = 0, .bytes = "d7ff0000000100000000"},
             {.seconds = 0, .nanoseconds = 1, .bytes = "d7ff0000000400000000"},
             {.seconds = 1514862245, .nanoseconds = 678901234, .bytes = "d7ffa1dcd7c85a4af6a5"},
             {.seconds = 17179869183, .nanoseconds = 999999999, .bytes = "d7ffee6b27ffffffffff"},
             {.seconds = 17179869184, .nanoseconds = 0, .bytes = "c70cff000000000000000400000000"},
             {.seconds = -1, .nanoseconds = 0, .bytes = "c70cff00000000ffffffffffffffff"},
             {.seconds = -1, .nanoseconds = 500000000, .bytes = "c70cff1dcd6500ffffffffffffffff"},
             {.seconds = INT64_MIN, .nanoseconds = 0, .bytes = "c70cff000000008000000000000000"},
             {
                 .seconds = INT64_MAX,
                 .nanoseconds = 999999999,
                 .bytes = "c70cff3b9ac9ff7fffffffffffffff",
             },
         }) {
        BOOST_TEST_EQ(written([&](enc& e) { (void)e.timestamp({r.seconds, r.nanoseconds}); }),
                      r.bytes);
    }
    BOOST_TEST(failure([](enc& e) { (void)e.timestamp({0, 1000000000}); }) ==
               mp::errc::invalid_timestamp);
    // A type -1 extension must be a timestamp unless timestamps are opaque.
    BOOST_TEST(failure([](enc& e) { (void)e.ext(-1, mp::as_bytes("abc")); }) ==
               mp::errc::invalid_timestamp);
    auto const nsec_high = hex("ee 6b 28 00 00 00 00 00");
    BOOST_TEST(failure([&](enc& e) { (void)e.ext(-1, nsec_high); }) == mp::errc::invalid_timestamp);
    BOOST_TEST(failure([](enc& e) { (void)e.begin_ext(-1, 4); }) == mp::errc::invalid_argument);
    mp::encode_options opaque;
    opaque.timestamps = mp::timestamp_policy::opaque;
    BOOST_TEST_EQ(written([](enc& e) { (void)e.ext(-1, mp::as_bytes("abc")); }, opaque),
                  "c703ff616263");
    BOOST_TEST_EQ(written(
                      [](enc& e) {
                          (void)e.begin_ext(-1, 1);
                          (void)e.write_payload(mp::as_bytes("z"));
                      },
                      opaque),
                  "d4ff7a");
}

void streamed_payloads() {
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_str(5);
                      (void)e.write_payload(mp::as_bytes("he"));
                      (void)e.write_payload({});
                      (void)e.write_payload(mp::as_bytes("llo"));
                  }),
                  "a568656c6c6f");
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_array(2);
                      (void)e.begin_bin(0);
                      (void)e.begin_ext(3, 2, mp::format::ext16);
                      (void)e.write_payload(mp::as_bytes("ab"));
                      (void)e.end_array();
                  }),
                  "92c400c80002036162");
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_str(2);
                   (void)e.write_payload(mp::as_bytes("abc"));
               }) == mp::errc::count_mismatch);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_array(2);
                   (void)e.begin_str(2);
                   (void)e.nil();
               }) == mp::errc::invalid_state);
    BOOST_TEST(failure([](enc& e) { (void)e.write_payload(mp::as_bytes("a")); }) ==
               mp::errc::invalid_state);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_str(2);
                   (void)e.finish();
               }) == mp::errc::incomplete);
    // Lengths and counts beyond 32 bits are refused before any byte.
    for (auto op : std::vector<boost::system::result<void> (*)(enc&)>{
             [](enc& e) { return e.begin_str(std::uint64_t{1} << 32u); },
             [](enc& e) { return e.begin_bin(std::uint64_t{1} << 32u); },
             [](enc& e) { return e.begin_ext(1, std::uint64_t{1} << 32u); },
             [](enc& e) { return e.begin_array(std::uint64_t{1} << 32u); },
             [](enc& e) { return e.begin_map(std::uint64_t{1} << 32u); },
         }) {
        bytes out;
        mp::append_sink<bytes> const sink(out);
        enc e(sink);
        BOOST_TEST(op(e).error() == mp::errc::length_overflow);
        BOOST_TEST(out.empty());
    }
}

void misuse() {
    // Ends that do not match, counts that do not match, unclosed and repeated roots.
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_array(1);
                   (void)e.nil();
                   (void)e.end_map();
               }) == mp::errc::invalid_state);
    BOOST_TEST(failure([](enc& e) { (void)e.end_array(); }) == mp::errc::invalid_state);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_array(1);
                   (void)e.nil();
                   (void)e.nil();
               }) == mp::errc::count_mismatch);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_array(2);
                   (void)e.nil();
                   (void)e.end_array();
               }) == mp::errc::count_mismatch);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_map(1);
                   (void)e.str("key without value");
                   (void)e.end_map();
               }) == mp::errc::count_mismatch);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_map(1);
                   (void)e.nil();
                   (void)e.nil();
                   (void)e.nil();
               }) == mp::errc::count_mismatch);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.begin_array(1);
                   (void)e.finish();
               }) == mp::errc::incomplete);
    BOOST_TEST(failure([](enc& e) { (void)e.finish(); }) == mp::errc::incomplete);
    BOOST_TEST(failure([](enc& e) {
                   (void)e.nil();
                   (void)e.nil();
               }) == mp::errc::trailing_data);
    // The first failure is kept, every later operation reports it, nothing more is written.
    bytes out;
    mp::append_sink<bytes> const sink(out);
    enc e(sink);
    BOOST_TEST(e.begin_array(1).has_value());
    BOOST_TEST(e.nil().has_value());
    BOOST_TEST(e.nil().error() == mp::errc::count_mismatch);
    BOOST_TEST(e.end_array().error() == mp::errc::count_mismatch);
    BOOST_TEST(e.integer(1).error() == mp::errc::count_mismatch);
    BOOST_TEST(e.str("x").error() == mp::errc::count_mismatch);
    BOOST_TEST(e.finish().error() == mp::errc::count_mismatch);
    BOOST_TEST(!e.done());
    BOOST_TEST_EQ(hex_of(out), "91c0");
    BOOST_TEST_EQ(e.bytes_written(), 2u);
    // Reset starts a new root on the same sink.
    e.reset();
    BOOST_TEST(!e.error());
    BOOST_TEST(e.integer(-1).has_value());
    BOOST_TEST(e.done());
    BOOST_TEST(e.finish().has_value());
    BOOST_TEST_EQ(hex_of(out), "91c0ff");
    BOOST_TEST_EQ(e.bytes_written(), 1u);
    BOOST_TEST_EQ(e.depth(), 0u);
}

void refused_payload() {
    auto const check = [](std::string_view expected, auto write) {
        auto const token = hex(expected);
        for (std::size_t room = 0; room <= token.size(); ++room) {
            std::array<std::byte, 16> storage{};
            storage.fill(std::byte{0xdd});
            mp::span_sink sink{std::span(storage).first(1 + room)};
            mp::encoder writer(sink);
            BOOST_TEST(writer.begin_array(1).has_value());
            auto const prefix = storage;
            auto const result = write(writer);
            if (room == token.size()) {
                BOOST_TEST(result.has_value());
                BOOST_TEST(writer.end_array().has_value() && writer.done());
                BOOST_TEST_EQ(writer.bytes_written(), 1 + room);
                BOOST_TEST_EQ(sink.position(), writer.bytes_written());
                BOOST_TEST_EQ(hex_of(sink.written().subspan(1)), expected);
            } else {
                BOOST_TEST(result.error() == webcpp::wire::errc::insufficient_buffer);
                BOOST_TEST(writer.nil().error() == webcpp::wire::errc::insufficient_buffer);
                BOOST_TEST(!writer.done());
                BOOST_TEST_EQ(sink.position(), 1u);
                BOOST_TEST_EQ(writer.bytes_written(), 1u);
                BOOST_TEST(storage == prefix);
                if (room != 0) {
                    writer.reset();
                    BOOST_TEST(writer.nil().has_value());
                    BOOST_TEST_EQ(writer.bytes_written(), 1u);
                    BOOST_TEST_EQ(sink.position(), 2u);
                }
            }
        }
    };
    check("a3616263", [](auto& e) { return e.str("abc"); });
    check("c403616263", [](auto& e) { return e.bin(mp::as_bytes("abc")); });
    check("c70307616263", [](auto& e) { return e.ext(7, mp::as_bytes("abc")); });
    check("d6ff00000001", [](auto& e) { return e.timestamp({1, 0}); });

    // An earlier successful call stays committed if a later fragment does not fit.
    std::array<std::byte, 2> storage{};
    mp::span_sink sink(storage);
    mp::encoder writer(sink);
    BOOST_TEST(writer.begin_str(3).has_value());
    BOOST_TEST(writer.write_payload(mp::as_bytes("abc")).error() ==
               webcpp::wire::errc::insufficient_buffer);
    BOOST_TEST_EQ(hex_of(sink.written()), "a3");
    BOOST_TEST_EQ(writer.bytes_written(), 1u);

    // One event can carry the head and just the first part of a string.
    std::array<std::byte, 1> empty{};
    mp::encoder event_writer{mp::span_sink(empty)};
    mp::event part{};
    part.kind = mp::event_kind::str;
    part.format = mp::format::fixstr;
    part.partial = true;
    part.size = 3;
    part.data = mp::as_bytes("a");
    BOOST_TEST(event_writer.write_event(part).error() == webcpp::wire::errc::insufficient_buffer);
    BOOST_TEST_EQ(event_writer.bytes_written(), 0u);
    BOOST_TEST_EQ(event_writer.sink().position(), 0u);
    BOOST_TEST(empty[0] == std::byte{});
}

struct refusing_sink {
    std::size_t copied{};
    std::size_t attempts{};

    void write(mp::byte_view input, error_code& /*ec*/) { copied += input.size(); }

    void write_borrowed(mp::byte_view /*input*/, error_code& ec) {
        ++attempts;
        ec = webcpp::wire::make_error_code(webcpp::wire::errc::sink_rejected);
    }
};

void downstream_refusal() {
    refusing_sink sink;
    mp::encoder writer(sink);
    BOOST_TEST(writer.str("abc").error() == webcpp::wire::errc::sink_rejected);
    BOOST_TEST(writer.nil().error() == webcpp::wire::errc::sink_rejected);
    BOOST_TEST_EQ(sink.attempts, 1u);
    BOOST_TEST_EQ(sink.copied, 1u);
    BOOST_TEST_EQ(writer.bytes_written(), sink.copied);
}

void budgets_and_sinks() {
    mp::encode_options o;
    o.max_depth = 2;
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_array(1);
                       (void)e.begin_array(1);
                       (void)e.begin_array(1);
                   },
                   o) == mp::errc::depth_limit_exceeded);
    o = {};
    o.max_output_bytes = 3;
    BOOST_TEST(failure([](enc& e) { (void)e.str("abc"); }, o) == mp::errc::output_limit_exceeded);
    BOOST_TEST_EQ(written([](enc& e) { (void)e.str("ab"); }, o), "a26162");
    // Counting, then writing into exactly sized storage.
    mp::count_sink counter;
    mp::encoder measure(counter);
    auto const document = [](auto& e) {
        (void)e.begin_map(1);
        (void)e.str("k");
        (void)e.bin(mp::as_bytes("value"));
        (void)e.end_map();
    };
    document(measure);
    BOOST_TEST(measure.done());
    std::vector<std::byte> exact(counter.position());
    mp::span_sink into(exact);
    mp::encoder writer(into);
    document(writer);
    BOOST_TEST(writer.done());
    BOOST_TEST_EQ(hex_of(exact), "81a16bc40576616c7565");
    // Characters work as well as bytes.
    std::string text;
    mp::append_sink<std::string> const chars(text);
    mp::encoder<mp::append_sink<std::string>> to_text(chars);
    BOOST_TEST(to_text.str("hi").has_value());
    BOOST_TEST_EQ(text, std::string("\xa2hi"));
    // A borrowing sink receives payloads by reference.
    webcpp::wire::packet packet;
    webcpp::wire::packet_sink const borrowing{&packet};
    mp::encoder<webcpp::wire::packet_sink> lender(borrowing);
    std::string const payload(100, 'p');
    BOOST_TEST(lender.str(payload).has_value());
    std::vector<std::byte> drained(200);
    auto const n = packet.copy_into(drained);
    BOOST_TEST_EQ(n, 102u);
    BOOST_TEST_EQ(hex_of(mp::byte_view(drained).first(2)), "d964");
    // An encoder over a handle moves and returns by value, as a pull serializer needs.
    webcpp::wire::packet later;
    auto const make = [&] {
        return mp::encoder<webcpp::wire::packet_sink>(webcpp::wire::packet_sink{&later});
    };
    auto moved = make();
    BOOST_TEST(moved.begin_array(1).has_value());
    auto relocated = std::move(moved);
    BOOST_TEST(relocated.integer(7).has_value());
    BOOST_TEST(relocated.end_array().has_value() && relocated.done());
    std::array<std::byte, 8> pulled{};
    BOOST_TEST_EQ(later.copy_into(pulled), 2u);
    BOOST_TEST_EQ(hex_of(mp::byte_view(pulled).first(2)), "9107");
    // A sink held by value is reachable through the encoder.
    std::array<std::byte, 4> owned_storage{};
    mp::encoder owning{mp::span_sink(owned_storage)};
    BOOST_TEST(owning.nil().has_value());
    BOOST_TEST_EQ(owning.sink().position(), 1u);
}

void compatibility_and_utf8() {
    mp::encode_options compat;
    compat.compatibility = true;
    BOOST_TEST_EQ(written([](enc& e) { (void)e.str(std::string(32, 'x')); }, compat).substr(0, 6),
                  "da0020");
    BOOST_TEST_EQ(written([](enc& e) { (void)e.str(std::string(31, 'x')); }, compat).substr(0, 2),
                  "bf");
    BOOST_TEST(failure([](enc& e) { (void)e.str("a", mp::format::str8); }, compat) ==
               mp::errc::invalid_width);
    BOOST_TEST(failure([](enc& e) { (void)e.bin(mp::as_bytes("a")); }, compat) ==
               mp::errc::unsupported_value);
    // Raw str bytes by default; well-formed UTF-8 when asked.
    BOOST_TEST_EQ(written([](enc& e) { (void)e.str("\xff"); }), "a1ff");
    mp::encode_options checked;
    checked.validate_utf8 = true;
    BOOST_TEST(failure([](enc& e) { (void)e.str("\xff"); }, checked) == mp::errc::invalid_utf8);
    BOOST_TEST(failure([](enc& e) { (void)e.str("\xed\xa0\x80"); }, checked) ==
               mp::errc::invalid_utf8);
    BOOST_TEST_EQ(written([](enc& e) { (void)e.str("\xc3\xa9"); }, checked), "a2c3a9");
    // A sequence split across fragments is still checked as a whole.
    BOOST_TEST_EQ(written(
                      [](enc& e) {
                          (void)e.begin_str(2);
                          (void)e.write_payload(mp::as_bytes("\xc3"));
                          (void)e.write_payload(mp::as_bytes("\xa9"));
                      },
                      checked),
                  "a2c3a9");
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_array(2);
                       (void)e.begin_str(1);
                       (void)e.write_payload(mp::as_bytes("\xc3"));
                   },
                   checked) == mp::errc::invalid_utf8);
}

// A local refusal preserves earlier successful calls, including earlier fragments.
void local_refusal() {
    auto const check = [](mp::encode_options options, mp::errc expected, auto prepare, auto write) {
        bytes out;
        enc e(mp::append_sink<bytes>(out), options);
        BOOST_TEST(prepare(e));
        auto const prefix = out;
        auto const result = write(e);
        BOOST_TEST(!result && result.error() == expected);
        BOOST_TEST(!e.done() && e.error() == expected);
        BOOST_TEST(e.nil().error() == expected);
        BOOST_TEST_EQ(hex_of(out), hex_of(prefix));
        BOOST_TEST_EQ(e.bytes_written(), prefix.size());
        e.reset();
        BOOST_TEST(e.nil().has_value() && e.done());
        BOOST_TEST_EQ(e.bytes_written(), 1u);
    };

    mp::encode_options det;
    det.profile = mp::encoding_profile::deterministic;
    auto const text = [](enc& e) { return e.begin_map(2) && e.str("bb") && e.nil(); };
    for (bool const duplicate : {false, true}) {
        auto const why = duplicate ? mp::errc::duplicate_key : mp::errc::unordered_keys;
        check(det, why, text, [duplicate](enc& e) { return e.str(duplicate ? "bb" : "ba"); });
        check(
            det, why, [](enc& e) { return e.begin_map(2) && e.integer(2) && e.nil(); },
            [duplicate](enc& e) { return e.integer(duplicate ? 2 : 1); });
        check(
            det, why, [](enc& e) { return e.begin_map(2) && e.boolean(true) && e.nil(); },
            [duplicate](enc& e) { return e.boolean(duplicate); });
        check(
            det, why,
            [text](enc& e) {
                return text(e) && e.begin_str(2) && e.write_payload(mp::as_bytes("b"));
            },
            [duplicate](enc& e) { return e.write_payload(mp::as_bytes(duplicate ? "b" : "a")); });
    }

    mp::encode_options checked;
    checked.validate_utf8 = true;
    check(
        checked, mp::errc::invalid_utf8,
        [](enc& e) { return e.begin_str(3) && e.write_payload(mp::as_bytes("x")); },
        [](enc& e) { return e.write_payload(mp::as_bytes("\xe2\x82")); });
}

void deterministic() {
    mp::encode_options det;
    det.profile = mp::encoding_profile::deterministic;
    // Keys strictly increase by their encoded bytes, whatever their kind.
    BOOST_TEST_EQ(written(
                      [](enc& e) {
                          (void)e.begin_map(4);
                          (void)e.integer(1);
                          (void)e.nil();
                          (void)e.str("a");
                          (void)e.nil();
                          (void)e.str("b");
                          (void)e.nil();
                          (void)e.nil();
                          (void)e.nil();
                          (void)e.end_map();
                      },
                      det),
                  "8401c0a161c0a162c0c0c0");
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_map(2);
                       (void)e.str("b");
                       (void)e.nil();
                       (void)e.str("a");
                   },
                   det) == mp::errc::unordered_keys);
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_map(2);
                       (void)e.str("a");
                       (void)e.nil();
                       (void)e.str("a");
                   },
                   det) == mp::errc::duplicate_key);
    // "name" (a4 6e...) precedes "length" (a6 6c...): the shorter head sorts first.
    BOOST_TEST_EQ(written(
                      [](enc& e) {
                          (void)e.begin_map(2);
                          (void)e.str("name");
                          (void)e.str("demo");
                          (void)e.str("length");
                          (void)e.integer(42);
                          (void)e.end_map();
                      },
                      det),
                  "82a46e616d65a464656d6fa66c656e6774682a");
    // Container keys compare as whole encodings; maps nested in keys and values are checked.
    BOOST_TEST_EQ(written(
                      [](enc& e) {
                          (void)e.begin_map(2);
                          (void)e.begin_map(1);
                          (void)e.integer(1);
                          (void)e.nil();
                          (void)e.end_map();
                          (void)e.begin_map(2);
                          (void)e.integer(3);
                          (void)e.nil();
                          (void)e.integer(4);
                          (void)e.nil();
                          (void)e.end_map();
                          (void)e.begin_map(2);
                          (void)e.integer(1);
                          (void)e.nil();
                          (void)e.integer(2);
                          (void)e.nil();
                          (void)e.end_map();
                          (void)e.nil();
                          (void)e.end_map();
                      },
                      det),
                  "828101c08203c004c08201c002c0c0");
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_map(2);
                       (void)e.begin_array(1);
                       (void)e.integer(2);
                       (void)e.end_array();
                       (void)e.nil();
                       (void)e.begin_array(1);
                       (void)e.integer(1);
                       (void)e.end_array();
                   },
                   det) == mp::errc::unordered_keys);
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_map(1);
                       (void)e.begin_map(2);
                       (void)e.integer(2);
                       (void)e.nil();
                       (void)e.integer(1);
                   },
                   det) == mp::errc::unordered_keys);
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_array(1);
                       (void)e.begin_map(2);
                       (void)e.integer(1);
                       (void)e.begin_map(2);
                       (void)e.str("y");
                       (void)e.nil();
                       (void)e.str("x");
                   },
                   det) == mp::errc::unordered_keys);
    // Only minimal widths.
    BOOST_TEST(failure([](enc& e) { (void)e.integer(1, mp::format::uint8); }, det) ==
               mp::errc::invalid_width);
    BOOST_TEST(failure([](enc& e) { (void)e.str("a", mp::format::str8); }, det) ==
               mp::errc::invalid_width);
    BOOST_TEST_EQ(written([](enc& e) { (void)e.integer(1, mp::format::positive_fixint); }, det),
                  "01");
    // Caller key storage and the key budget.
    std::array<std::byte, 4> keys{};
    bytes out;
    mp::append_sink<bytes> const sink(out);
    enc bounded(sink, det, mp::encoder_workspace{keys});
    (void)bounded.begin_map(2);
    (void)bounded.str("abc");
    (void)bounded.nil();
    BOOST_TEST(bounded.str("abcd").error() == mp::errc::workspace_exhausted);
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
    enc refused(sink, det, std::pmr::null_memory_resource());
    BOOST_TEST(refused.begin_map(1).has_value());
    BOOST_TEST(refused.str("a").error() == mp::errc::allocation_failure);
    BOOST_TEST(refused.nil().error() == mp::errc::allocation_failure);
#endif
    mp::encode_options tiny = det;
    tiny.max_key_bytes = 2;
    BOOST_TEST(failure(
                   [](enc& e) {
                       (void)e.begin_map(1);
                       (void)e.str("abc");
                   },
                   tiny) == mp::errc::output_limit_exceeded);
    // Without the profile, call order is kept.
    BOOST_TEST_EQ(written([](enc& e) {
                      (void)e.begin_map(2);
                      (void)e.str("b");
                      (void)e.nil();
                      (void)e.str("a");
                      (void)e.nil();
                      (void)e.end_map();
                  }),
                  "82a162c0a161c0");
}

// A workspace, or a profile that retains no key, takes nothing from any resource, moved or not:
// no standard container is constructed, for which a debug MSVC STL would allocate bookkeeping.
void storage_without_containers() {
    block_counter watched;
    auto* const previous = std::pmr::set_default_resource(&watched);
    {
        std::array<std::byte, 32> storage{};
        mp::span_sink sink(storage);
        mp::encode_options det;
        det.profile = mp::encoding_profile::deterministic;
        std::array<std::byte, 8> keys{};
        mp::encoder bounded(sink, det, mp::encoder_workspace{keys});
        BOOST_TEST(bounded.begin_map(2).has_value());
        BOOST_TEST(bounded.str("a").has_value());
        BOOST_TEST(bounded.nil().has_value());
        auto moved = std::move(bounded);
        BOOST_TEST(moved.str("b").has_value());
        BOOST_TEST(moved.nil().has_value());
        BOOST_TEST(moved.end_map().has_value() && moved.done());
        mp::encoder general(sink);
        BOOST_TEST(general.begin_map(1).has_value());
        BOOST_TEST(general.str("c").has_value());
        auto relocated = std::move(general);
        BOOST_TEST(relocated.nil().has_value());
        BOOST_TEST(relocated.end_map().has_value() && relocated.done());
        BOOST_TEST_EQ(hex_of(sink.written()), "82a161c0a162c081a163c0");
    }
    std::pmr::set_default_resource(previous);
    BOOST_TEST_EQ(watched.blocks(), 0u);
}

// A parser event can refer to its timestamp scratch or the caller's
// current input fragment. Neither is stable after the callback returns.
void queued_events() {
    struct relay {
        webcpp::wire::packet packet;
        mp::encoder<webcpp::wire::packet_sink> writer{webcpp::wire::packet_sink{&packet}};

        bool on_event(mp::event const& e, error_code& ec) {
            if (auto const result = writer.write_event(e); !result) {
                ec = result.error();
                return false;
            }
            return true;
        }
    };

    auto const check = [](bytes const& input, bool reuse) {
        mp::basic_parser<relay> parser(mp::parse_options{});
        error_code ec;
        std::byte slot{};
        for (std::size_t i = 0; i < input.size(); ++i) {
            slot = input[i];
            auto const part = reuse ? mp::byte_view(&slot, 1) : mp::byte_view(input).subspan(i, 1);
            BOOST_TEST_EQ(parser.write_some(i + 1 < input.size(), part, ec), 1u);
            BOOST_TEST(!ec);
        }
        auto& h = parser.handler();
        BOOST_TEST(parser.done() && h.writer.done());
        BOOST_TEST_EQ(h.writer.bytes_written(), input.size());
        bytes out(input.size());
        BOOST_TEST_EQ(h.packet.copy_into(out), input.size());
        BOOST_TEST_EQ(hex_of(out), hex_of(input));
    };

    // Two timestamp32 values share the parser's scratch even with stable input.
    check(hex("92 d6 ff 00 00 00 01 d6 ff 00 00 00 02"), false);
    // Both initial and final fragments of a str, a bin and an ext reuse one input byte.
    check(hex("93 a2 61 62 c4 02 63 64 d5 07 65 66"), true);
}

void inconsistent_fragments() {
    auto const check = [](std::uint32_t offset, bool partial, std::string_view data) {
        std::array<std::byte, 8> storage{};
        mp::encoder writer{mp::span_sink(storage)};
        mp::event e{};
        e.kind = mp::event_kind::str;
        e.format = mp::format::fixstr;
        e.size = 3;
        if (offset != 0) {
            e.partial = true;
            e.data = mp::as_bytes("a");
            BOOST_TEST(writer.write_event(e).has_value());
        }
        auto const prefix = storage;
        auto const count = writer.bytes_written();
        e.fragment_offset = offset;
        e.partial = partial;
        e.data = mp::as_bytes(data);
        BOOST_TEST(writer.write_event(e).error() == mp::errc::count_mismatch);
        BOOST_TEST(!writer.done());
        BOOST_TEST(writer.nil().error() == mp::errc::count_mismatch);
        BOOST_TEST_EQ(writer.bytes_written(), count);
        BOOST_TEST_EQ(writer.sink().position(), count);
        BOOST_TEST(storage == prefix);
    };
    check(0, false, "a");
    check(0, true, "abc");
    check(2, false, "b");
    check(1, false, "b");
    check(4, false, "");
    check(1, false, "bcd");
}

void changed_fragment_identity() {
    auto const check = [](bool ext, auto change, mp::errc expected) {
        bytes out;
        mp::encoder writer{mp::append_sink<bytes>(out)};
        mp::event part{};
        part.kind = ext ? mp::event_kind::ext : mp::event_kind::str;
        part.format = ext ? mp::format::ext8 : mp::format::fixstr;
        part.ext_type = 1;
        part.partial = true;
        part.size = 3;
        part.data = mp::as_bytes("a");
        BOOST_TEST(writer.write_event(part).has_value());
        auto const prefix = out;
        part.partial = false;
        part.fragment_offset = 1;
        part.data = mp::as_bytes("bc");
        change(part);
        BOOST_TEST(writer.write_event(part).error() == expected);
        BOOST_TEST(!writer.done());
        BOOST_TEST(out == prefix);
        BOOST_TEST_EQ(writer.bytes_written(), prefix.size());
        BOOST_TEST(writer.finish().error() == expected);
    };
    // A matching remaining byte count does not identify the opening event.
    check(
        false,
        [](mp::event& e) {
            e.size = 4;
            e.fragment_offset = 2;
        },
        mp::errc::count_mismatch);
    check(false, [](mp::event& e) { e.kind = mp::event_kind::bin; }, mp::errc::invalid_state);
    check(false, [](mp::event& e) { e.format = mp::format::str8; }, mp::errc::invalid_state);
    check(true, [](mp::event& e) { e.ext_type = 2; }, mp::errc::invalid_state);
}

void event_copies() {
    // Writing back every native event reproduces the input, non-minimal widths included.
    for (const auto* text : {
             "81 a1 61 2a",
             "dc 00 02 de 00 01 c3 c2 da 00 02 c2 80",
             "df 00 00 00 01 d9 01 61 cd 00 01",
             "c8 00 01 05 ff",
             "95 d0 05 ca 7f 80 00 01 cb 7f f0 00 00 00 00 00 01 c5 00 00 c9 00 00 00 00 01",
             "c7 0c ff 1d cd 65 00 ff ff ff ff ff ff ff ff",
         }) {
        auto const input = hex(text);
        mp::cursor c(input);
        bytes out;
        mp::append_sink<bytes> const sink(out);
        enc copy(sink);
        error_code ec;
        while (!c.done()) {
            BOOST_TEST(copy.write_event(c.current()).has_value());
            c.next(ec);
        }
        BOOST_TEST(copy.done());
        BOOST_TEST_EQ(hex_of(out), hex_of(input));
    }

    // Fragments of the push parser copy too.
    struct copier {
        bytes out{};
        mp::append_sink<bytes> sink{out};
        enc writer{sink};

        bool on_event(mp::event const& e, error_code& /*unused*/) {
            return writer.write_event(e).has_value();
        }
    };

    auto const input = hex("92 db 00 00 00 03 61 62 63 c6 00 00 00 02 01 02");
    mp::basic_parser<copier> p(mp::parse_options{});
    error_code ec;
    for (std::size_t i = 0; i < input.size(); ++i) {
        p.write_some(i + 1 < input.size(), mp::byte_view(input).subspan(i, 1), ec);
    }
    BOOST_TEST(!ec && p.done());
    BOOST_TEST_EQ(hex_of(p.handler().out), hex_of(input));
    // The deterministic profile refuses a non-minimal copy.
    mp::encode_options det;
    det.profile = mp::encoding_profile::deterministic;
    auto const wide = hex("d0 05");
    mp::cursor c(wide);
    BOOST_TEST(failure([&](enc& e) { (void)e.write_event(c.current()); }, det) ==
               mp::errc::invalid_width);
}

}  // namespace

int main() {
    fixtures();
    integers();
    floats();
    sized_families();
    containers();
    timestamps();
    streamed_payloads();
    misuse();
    refused_payload();
    downstream_refusal();
    budgets_and_sinks();
    compatibility_and_utf8();
    local_refusal();
    deterministic();
    storage_without_containers();
    queued_events();
    inconsistent_fragments();
    changed_fragment_identity();
    event_copies();
    return boost::report_errors();
}
