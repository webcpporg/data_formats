// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Encoder misuse under deterministic random operation sequences (seed
// 20261219): a refused call writes nothing, the first error is kept and
// reported by every later call, and the output always agrees with the
// encoder's state: a complete root decodes without error, an incomplete one
// is a truncated document.

#include "support.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <print>
#include <random>
#include <string>

namespace {

using namespace test;
using sink = ub::append_sink<std::string>;
using encoder = ub::encoder<sink>;

constexpr std::uint64_t seed = 20261219;

class operations {
    std::mt19937_64 rng_;

    std::uint64_t pick(std::uint64_t n) { return rng_() % n; }

    ub::marker any_marker() {
        static constexpr std::array<ub::marker, 20> all{
            ub::marker::none,          ub::marker::null,    ub::marker::boolean_true,
            ub::marker::boolean_false, ub::marker::int8,    ub::marker::uint8,
            ub::marker::int16,         ub::marker::int32,   ub::marker::int64,
            ub::marker::float32,       ub::marker::float64, ub::marker::high_precision,
            ub::marker::character,     ub::marker::string,  ub::marker::array_begin,
            ub::marker::object_begin,  ub::marker::noop,    ub::marker::array_end,
            ub::marker::type,          ub::marker::count,
        };
        return all[pick(all.size())];
    }

    ub::container_header header() {
        ub::container_header h;
        if (pick(3) != 0u) {
            h.count = pick(4);
        }
        if (pick(3) == 0u) {
            h.type = any_marker();
        }
        return h;
    }

public:
    explicit operations(std::uint64_t s) : rng_(s) {}

    encoder::result_type apply(encoder& e) {
        static constexpr std::array<std::string_view, 6> texts{
            "", "a", "\xc3\xa9", "\xff", "\xed\xa0\x80", "N",
        };
        static constexpr std::array<std::string_view, 6> numbers{
            "0", "-1.5e3", "01", "", "1.", "123456789012345678901234",
        };
        static constexpr std::array<std::byte, 3> blob{
            std::byte{1},
            std::byte{0x4e},
            std::byte{0xff},
        };
        switch (pick(17)) {
            case 0: return e.null();
            case 1: return e.boolean(pick(2) != 0);
            // The arithmetic shift of a signed value spreads magnitudes over both signs.
            // NOLINTNEXTLINE(bugprone-signed-bitwise)
            case 2: return e.integer(static_cast<std::int64_t>(rng_()) >> pick(64));
            case 3: return e.integer(static_cast<std::int64_t>(pick(600)) - 300, any_marker());
            case 4: return e.float32(std::bit_cast<float>(static_cast<std::uint32_t>(rng_())));
            case 5: return e.float64(std::bit_cast<double>(rng_()));
            case 6: return e.high_precision(numbers[pick(numbers.size())]);
            case 7: return e.character(static_cast<char>(pick(256)));
            case 8: return e.string(texts[pick(texts.size())]);
            case 9: return e.key(texts[pick(texts.size())]);
            case 10: return e.begin_array(header());
            case 11: return e.end_array();
            case 12: return e.begin_object(header());
            case 13: return e.end_object();
            case 14: return e.uint8_array(std::span(blob).first(pick(4)));
            case 15: return e.noop();
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            default: return e.integer((std::numeric_limits<std::uint64_t>::max)() - pick(5));
        }
    }

    std::size_t length() { return 1 + pick(40); }
};

void sequences() {
    operations ops(seed);
    std::size_t complete = 0;
    std::size_t failed = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string out;
        ub::encode_options o;
        o.max_depth = 6;
        encoder e{sink(out), o};
        code first;
        auto const n = ops.length();
        for (std::size_t j = 0; j < n; ++j) {
            auto const before = out.size();
            auto const r = ops.apply(e);
            if (!r && !first) {
                first = r.error();
            }
            if (first) {
                BOOST_TEST(r.error() == first);
                BOOST_TEST_EQ(out.size(), before);
            }
            BOOST_TEST(e.error() == first);
            BOOST_TEST_EQ(e.bytes_written(), out.size());
        }
        auto const back = cursor_whole(ub::as_bytes(out));
        if (e.done()) {
            ++complete;
            if (!BOOST_TEST(!back.error)) {
                std::println("seed {} sequence {}: {}", static_cast<unsigned long long>(seed), i,
                             to_hex(ub::as_bytes(out)));
            }
        } else {
            // Never an invalid byte: the output is a prefix of some document. It can
            // already be complete on the wire when the open containers are counted
            // and full, while the encoder still waits for their closing calls.
            parser prefix(ub::parse_options{});
            code ec;
            prefix.write_some(true, ub::as_bytes(out), ec);
            if (!BOOST_TEST(!ec)) {
                std::println("seed {} sequence {}: {} {}", static_cast<unsigned long long>(seed), i,
                             ec.message(), to_hex(ub::as_bytes(out)));
            }
            if (prefix.done()) {
                BOOST_TEST(e.depth() > 0);
            } else {
                BOOST_TEST(back.error == ub::errc::incomplete);
            }
        }
        failed += first ? 1 : 0;
    }
    // Both outcomes are exercised.
    BOOST_TEST(complete > 1000);
    BOOST_TEST(failed > 1000);
}

}  // namespace

int main() {
    sequences();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
