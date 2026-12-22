// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Differential and property tests over deterministic random documents
// (splitmix64, seed recorded below): the encoder writes a document and its
// expected trace; the parser (whole and split), the cursor and the views
// must accept it with exactly that trace and re-encode it bit for bit.
// Mutated inputs must get the same verdict, error and offset from all three.

#include "build.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <print>
#include <string>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
using namespace webcpp::test;

/** The recorded seed of every run. */
constexpr std::uint64_t seed = 0x5eed'b50e'2026'1219ULL;

/** splitmix64: small, fast and identical on every platform. */
struct random {
    std::uint64_t state;

    std::uint64_t next() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }

    std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }
};

using sink_type = bson::append_sink<std::vector<std::byte>>;
using encoder_type = bson::encoder<sink_type>;

struct generator {
    random rng;
    encoder_type& out;
    std::string trace;

    static void check(boost::system::result<void> r) {
        if (!r) {
            BOOST_TEST(false);
            std::println("generator: {}", r.error().message());
        }
    }

    std::string text() {
        static constexpr auto pieces = std::to_array<std::string_view>({
            "a",
            "key",
            "",
            "\xc3\xa9",
            "\xe2\x98\x86",
            "\xf0\x9f\x98\x80",
            "x y",
            "$",
            ".",
        });
        std::string s;
        auto const n = rng.below(4);
        for (std::size_t i = 0; i < n; ++i) {
            s += pieces[rng.below(pieces.size())];
        }
        return s;
    }

    std::string content() {
        auto s = text();
        if (rng.below(4) == 0) {
            s += std::string_view("\0z", 2);
        }
        return s;
    }

    bytes blob() {
        bytes b(rng.below(6));
        for (auto& x : b) {
            x = static_cast<std::byte>(rng.next());
        }
        return b;
    }

    // The generator recurses over nesting it bounds: containers stop at depth 5.
    // NOLINTNEXTLINE(misc-no-recursion)
    void members(int depth) {
        auto const n = depth == 0 ? 1 + rng.below(10) : rng.below(5);
        for (std::size_t i = 0; i < n; ++i) {
            // Repeated names occur on purpose.
            auto const k = rng.below(5) == 0 ? std::string("dup") : text();
            check(out.key(k));
            token(trace, "k" + quote(k));
            value(depth);
        }
    }

    // NOLINTNEXTLINE(misc-no-recursion): one with members, bounded at depth 5
    void value(int depth) {
        auto const pick = rng.below(depth > 4 ? 18 : 23);
        switch (pick) {
            case 0: {
                auto const bits = rng.next();
                check(out.float64(std::bit_cast<double>(bits)));
                token(trace, "d" + to_hex(le(bits, 8)));
                break;
            }
            case 1: {
                auto const s = content();
                check(out.string(s));
                token(trace, "s" + quote(s));
                break;
            }
            case 2: {
                auto const b = blob();
                auto const subtype = static_cast<std::uint8_t>(rng.below(3) == 0 ? rng.next() : 0);
                check(out.binary(b, subtype));
                token(trace, "x" + std::to_string(subtype) + ":" + to_hex(b));
                break;
            }
            case 3:
                check(out.undefined());
                token(trace, "undefined");
                break;
            case 4: {
                bson::object_id id;
                for (auto& x : id.bytes) {
                    x = static_cast<std::byte>(rng.next());
                }
                check(out.object_id(id));
                token(trace, "o" + to_hex(id.bytes));
                break;
            }
            case 5: {
                bool const b = rng.below(2) != 0u;
                check(out.boolean(b));
                token(trace, b ? "true" : "false");
                break;
            }
            case 6: {
                auto const v = static_cast<std::int64_t>(rng.next());
                check(out.datetime(v));
                token(trace, "t" + std::to_string(v));
                break;
            }
            case 7:
                check(out.null());
                token(trace, "null");
                break;
            case 8: {
                auto const pattern = text();
                std::string const options = (rng.below(2) != 0u) ? "imsux" : "i";
                check(out.regex(pattern, options));
                token(trace, "r" + quote(pattern) + quote(options));
                break;
            }
            case 9: {
                auto const ns = text();
                bson::object_id id;
                for (auto& x : id.bytes) {
                    x = static_cast<std::byte>(rng.next());
                }
                check(out.db_pointer(ns, id));
                token(trace, "p" + quote(ns) + to_hex(id.bytes));
                break;
            }
            case 10: {
                auto const s = content();
                check(out.javascript(s));
                token(trace, "j" + quote(s));
                break;
            }
            case 11: {
                auto const s = content();
                check(out.symbol(s));
                token(trace, "y" + quote(s));
                break;
            }
            case 12: {
                auto const v = static_cast<std::int32_t>(rng.next());
                check(out.int32(v));
                token(trace, "i" + std::to_string(v));
                break;
            }
            case 13: {
                bson::timestamp const ts{
                    .increment = static_cast<std::uint32_t>(rng.next()),
                    .seconds = static_cast<std::uint32_t>(rng.next()),
                };
                check(out.timestamp(ts));
                token(trace, "T" + std::to_string(ts.increment) + "," + std::to_string(ts.seconds));
                break;
            }
            case 14: {
                auto const v = static_cast<std::int64_t>(rng.next());
                check(out.int64(v));
                token(trace, "l" + std::to_string(v));
                break;
            }
            case 15: {
                bson::decimal128 d;
                for (auto& x : d.bytes) {
                    x = static_cast<std::byte>(rng.next());
                }
                check(out.decimal128(d));
                token(trace, "D" + to_hex(d.bytes));
                break;
            }
            case 16:
                check(out.min_key());
                token(trace, "minkey");
                break;
            case 17:
                check(out.max_key());
                token(trace, "maxkey");
                break;
            case 18:
            case 19:
                check(out.begin_document());
                token(trace, "{");
                members(depth + 1);
                check(out.end_document());
                token(trace, "}");
                break;
            case 20:
            case 21: {
                check(out.begin_array());
                token(trace, "[");
                auto const n = rng.below(5);
                for (std::size_t i = 0; i < n; ++i) {
                    value(depth + 1);
                }
                check(out.end_array());
                token(trace, "]");
                break;
            }
            default: {
                auto const code = content();
                check(out.begin_code_with_scope(code));
                token(trace, "(");
                token(trace, "c" + quote(code));
                check(out.begin_document());
                token(trace, "{");
                members(depth + 1);
                check(out.end_document());
                token(trace, "}");
                check(out.end_code_with_scope());
                token(trace, ")");
                break;
            }
        }
    }
};

/** Random documents with their expected traces. */
std::vector<std::pair<bytes, std::string>> corpus(std::size_t count) {
    std::vector<std::pair<bytes, std::string>> out;
    random rng{seed};
    while (out.size() < count) {
        bytes b;
        sink_type sink(b);
        encoder_type e(sink);
        generator g{.rng = random{rng.next()}, .out = e, .trace = {}};
        generator::check(e.begin_document());
        token(g.trace, "{");
        g.members(0);
        generator::check(e.end_document());
        token(g.trace, "}");
        BOOST_TEST(e.done());
        out.emplace_back(std::move(b), std::move(g.trace));
    }
    return out;
}

bool same_verdict(outcome const& a, outcome const& b) {
    return a.ok == b.ok && a.code == b.code && a.offset == b.offset &&
           (!a.ok || a.trace == b.trace);
}

// Generated documents: exact traces everywhere, split parsing, bit-exact re-encoding.
void round_trips(std::vector<std::pair<bytes, std::string>> const& docs) {
    random rng{seed ^ 1U};
    for (auto const& [input, expected] : docs) {
        auto const p = via_parser(input);
        auto const c = via_cursor(input);
        auto const v = via_view(input);
        BOOST_TEST(p.ok && c.ok && v.ok);
        BOOST_TEST_EQ(p.trace, expected);
        BOOST_TEST_EQ(c.trace, expected);
        BOOST_TEST_EQ(v.trace, expected);
        error_code ec;
        auto const again = reencode(input, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(again == input);
        // Three random split points.
        bson::basic_parser<trace_handler> split({});
        std::size_t at = 0;
        for (int i = 0; i < 3 && at < input.size(); ++i) {
            auto const n = rng.below(input.size() - at + 1);
            at += split.write_some(true, bson::byte_view(input).subspan(at, n), ec);
            BOOST_TEST(!ec);
        }
        split.write_some(false, bson::byte_view(input).subspan(at), ec);
        BOOST_TEST(!ec);
        BOOST_TEST(split.done());
        BOOST_TEST_EQ(split.handler().trace, expected);
    }
}

// Mutated documents: the three readers agree on acceptance, error and offset.
void agreement(std::vector<std::pair<bytes, std::string>> const& docs) {
    random rng{seed ^ 2U};
    std::size_t accepted = 0;
    std::size_t rejected = 0;
    std::size_t total = 0;
    for (auto const& [input, expected] : docs) {
        total += input.size();
        for (int m = 0; m < 16; ++m) {
            auto mutated = input;
            switch (rng.below(4)) {
                case 0:
                    mutated[rng.below(mutated.size())] = static_cast<std::byte>(rng.next());
                    break;
                case 1: mutated.resize(rng.below(mutated.size())); break;
                case 2:
                    mutated.insert(mutated.begin() +
                                       static_cast<std::ptrdiff_t>(rng.below(mutated.size() + 1)),
                                   static_cast<std::byte>(rng.next()));
                    break;
                default: {
                    auto const at = rng.below(mutated.size());
                    mutated[at] = static_cast<std::byte>(static_cast<unsigned>(mutated[at]) ^
                                                         (1u << rng.below(8)));
                    break;
                }
            }
            for (auto const keys :
                 {bson::array_key_policy::strict, bson::array_key_policy::accept}) {
                bson::parse_options o;
                o.array_keys = keys;
                auto const p = via_parser(mutated, o);
                auto const c = via_cursor(mutated, o);
                auto const v = via_view(mutated, o);
                if (!BOOST_TEST(same_verdict(p, c) && same_verdict(c, v))) {
                    std::println("disagreement on {}", to_hex(mutated));
                }
                (p.ok ? accepted : rejected) += 1;
            }
        }
    }
    // Both outcomes occur, so the comparison is not vacuous.
    BOOST_TEST(accepted > 0);
    BOOST_TEST(rejected > 0);
    std::println(
        "differential: seed {:016x}, {} documents ({} bytes), {} accepted and {} rejected mutants",
        seed, docs.size(), total, accepted, rejected);
}

}  // namespace

int main() {
    auto const docs = corpus(1000);
    round_trips(docs);
    agreement(docs);
    return boost::report_errors();
}
