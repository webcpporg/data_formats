// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Deterministic fuzz smoke: the fuzz entry point over seeds, every prefix of
// each seed and every single-byte replacement, under several dialect
// selectors; then an encoder-misuse smoke of random call sequences from a
// splitmix64 generator (seed 0x656E636F646572, "encoder") whose invariants
// are checked: a failure is sticky until reset, nothing is accepted after
// it, the byte count matches the sink, and every completed table reads back
// to exactly the fields written.

#include "harness.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

namespace csv = webcpp::data_formats::csv;
using boost::system::error_code;
using test::table;

namespace {

/** Feed one input and every single-byte replacement after the selector bytes. */
std::size_t mutate(std::string wire) {
    std::size_t runs = 0;
    auto const feed = [&](std::size_t n) {
        LLVMFuzzerTestOneInput(reinterpret_cast<std::uint8_t const*>(wire.data()), n);
        ++runs;
    };
    for (std::size_t n = 0; n <= wire.size(); ++n) {
        feed(n);
    }
    for (std::size_t i = 2; i < wire.size(); ++i) {
        auto const old = wire[i];
        for (int value = 0; value != 256; ++value) {
            wire[i] = static_cast<char>(value);
            feed(wire.size());
        }
        wire[i] = old;
    }
    return runs;
}

void entry_point() {
    auto const seeds = std::to_array<std::string_view>({
        "a,\"b,b\",\"c\"\"d\"\r\n",
        "name,length\r\ndemo,42\r\n",
        "\"aaa\",\"b\r\nbb\",\"ccc\"\r\nzzz,yyy,xxx",
        "\357\273\277a,\xE2\x82\xAC\r\n\r\n",
        "h,h\r\n1,\"\"\r\n,\n",
        "a\tb;c\x01,\"\"\"\"",
    });
    auto const selectors = std::to_array<std::array<char, 2>>({
        {'\x00', '\x00'},
        {'\xFF', '\xFF'},
        {'\x13', '\x24'},
        {'\xA6', '\x49'},
        {'\x59', '\x92'},
    });
    std::size_t runs = 0;
    for (auto const seed : seeds) {
        for (auto const& sel : selectors) {
            runs += mutate(std::string(sel.data(), sel.size()) + std::string(seed));
        }
    }
    BOOST_TEST(runs > 30000u);
}

struct generator {
    std::uint64_t state;

    std::uint64_t next() {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31U);
    }

    std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }
};

constexpr auto values = std::to_array<std::string_view>({
    "",
    "a",
    "b,c",
    "\"",
    "x\r\ny",
    " pad ",
    "\xC3",
    "\xA9",
    "\t",
    "\xE2\x82\xAC",
    "\x01",
    "=1",
    "\xEF\xBB\xBF",
});

csv::encode_options random_options(generator& g) {
    csv::encode_options o;
    o.dialect.header = g.below(2) == 0 ? csv::header_row::present : csv::header_row::absent;
    o.dialect.ragged = g.below(2) == 0 ? csv::ragged_rows::allow : csv::ragged_rows::reject;
    o.dialect.terminal = g.below(2) == 0 ? csv::terminal_empty::reject : csv::terminal_empty::field;
    o.dialect.empty =
        g.below(4) == 0 ? csv::empty_input::one_empty_field : csv::empty_input::no_records;
    o.dialect.text = static_cast<csv::text_validation>(g.below(3));
    o.quoting = g.below(4) == 0 ? csv::quoting::all : csv::quoting::minimal;
    if (g.below(4) == 0) {
        o.limits.max_record_bytes = 4 + g.below(12);
    }
    return o;
}

/** The encoder under test with a model of what it accepted. */
struct session {
    enum class phase : std::uint8_t { idle, table, row, part, done };

    std::string out;
    csv::string_sink sink{out};
    csv::encoder<csv::string_sink> e;
    table model;
    std::vector<std::string> row;
    std::string piece;
    phase at = phase::idle;

    explicit session(csv::encode_options const& o) : e(sink, o) {}

    /** The next call: legal for the phase eleven times in twelve, else any call. */
    int choose(generator& g) const {
        auto op = static_cast<int>(g.below(7));
        if (g.below(12) == 0) {
            return op;
        }
        switch (at) {
            case phase::idle: op = 0; break;
            case phase::table: op = model.size() < 4 && g.below(4) != 0 ? 1 : 6; break;
            case phase::row:
                op = row.empty() || g.below(3) != 0 ? 2 + static_cast<int>(g.below(3)) : 5;
                break;
            case phase::part: op = 2 + (2 * static_cast<int>(g.below(2))); break;
            case phase::done: break;
        }
        return op;
    }

    boost::system::result<void> field(std::string_view v) {
        auto r = e.field(v);
        if (r) {
            row.push_back(piece + std::string(v));
            piece.clear();
            at = phase::row;
        }
        return r;
    }

    boost::system::result<void> part(std::string_view v) {
        auto r = e.field_part(v);
        if (r) {
            piece += v;
            at = phase::part;
        }
        return r;
    }

    boost::system::result<void> apply(int op, generator& g) {
        auto const advance = [&](boost::system::result<void> r, phase next) {
            if (r) {
                at = next;
            }
            return r;
        };
        switch (op) {
            case 0: return advance(e.begin_table(), phase::table);
            case 1: row.clear(); return advance(e.begin_row(), phase::row);
            case 2:
            case 3: return field(values.at(g.below(values.size())));
            case 4: return part(values.at(g.below(values.size())));
            case 5: {
                auto const r = e.end_row();
                if (r) {
                    model.push_back(row);
                }
                return advance(r, phase::table);
            }
            default: return advance(e.end_table(), phase::done);
        }
    }
};

/** Run one random call sequence; return whether it failed, completed or neither. */
enum class verdict : std::uint8_t { failed, completed, open };

verdict run_round(generator& g) {
    auto const o = random_options(g);
    session s(o);
    error_code first;
    for (int step = 0; step < 40 && s.at != session::phase::done; ++step) {
        auto const r = s.apply(s.choose(g), g);
        if (first) {
            // Sticky: every call after the first failure reports it.
            BOOST_TEST(!r);
            BOOST_TEST(r.has_error() && r.error() == first);
        } else if (!r) {
            first = r.error();
        }
        BOOST_TEST_EQ(s.e.bytes_written(), s.out.size());
    }
    if (first) {
        BOOST_TEST_EQ(s.e.error(), first);
        s.e.reset();
        BOOST_TEST(!s.e.error());
        BOOST_TEST(!s.e.done());
        return verdict::failed;
    }
    if (!s.e.done()) {
        return verdict::open;
    }
    csv::parse_options read;
    read.dialect = o.dialect;
    read.limits = o.limits;
    auto const back = test::read_all(s.out, read);
    BOOST_TEST(!back.ec);
    BOOST_TEST(test::values(back) == s.model);
    return verdict::completed;
}

void encoder_misuse() {
    generator g{0x656E636F646572ull};
    std::size_t completed = 0;
    std::size_t failed = 0;
    for (int round = 0; round < 4000; ++round) {
        switch (run_round(g)) {
            case verdict::failed: ++failed; break;
            case verdict::completed: ++completed; break;
            case verdict::open: break;
        }
    }
    BOOST_TEST(completed > 50u);
    BOOST_TEST(failed > 500u);
}

}  // namespace

int main() {
    entry_point();
    encoder_misuse();
    return boost::report_errors();
}
