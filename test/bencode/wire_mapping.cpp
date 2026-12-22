// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Differential check: the shared wire::typed_reader driven by the Bencode
// cursor must fill the same destinations with the same errors as the
// direct Codecs decode_into operation.

#include <webcpp/data_formats/bencode/codecs.hpp>
#include "../support/result.hpp"

#include <webcpp/data_formats/bencode/adapters.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>

#include <boost/container/flat_map.hpp>
#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/ordered_index.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace be = webcpp::data_formats::bencode;
namespace wire = webcpp::wire;
using code = boost::system::error_code;
using namespace std::literals;

namespace model {
namespace {
struct file {
    std::vector<std::string> path;
    std::uint8_t size{};
    bool operator==(file const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file, (), (path, size))

struct metadata {
    std::vector<file> files;
    unsigned piece_length{};
    bool operator==(metadata const&) const = default;
};
BOOST_DESCRIBE_STRUCT(metadata, (), (files, piece_length))

struct torrent {
    std::unordered_map<std::string, std::string> layers;
    metadata info;
    bool operator==(torrent const&) const = default;
};
BOOST_DESCRIBE_STRUCT(torrent, (), (layers, info))

struct limits {
    std::int64_t low{};
    std::uint64_t high{};
    bool operator==(limits const&) const = default;
};
BOOST_DESCRIBE_STRUCT(limits, (), (low, high))

struct entry {
    std::string name;
    std::uint64_t length{};
    bool operator==(entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(entry, (), (name, length))

struct by_length {
    bool operator()(std::string const& x, std::string const& y) const {
        return x.size() < y.size();
    }
};
}  // namespace
}  // namespace model

template <>
inline constexpr std::string_view be::adapters::field_name<&model::file::size> = "length"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::metadata::piece_length> =
    "piece length"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::torrent::layers> =
    "piece layers"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::limits::low> = "k\0\xff"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::limits::high> = ""sv;

namespace {
namespace mi = boost::multi_index;
using unique_names = mi::multi_index_container<
    model::entry,
    mi::indexed_by<mi::sequenced<>,
                   mi::ordered_unique<mi::member<model::entry, std::string, &model::entry::name>>>>;

/** How the Wire path ended: the error, and whether any event reached the reader. */
struct outcome {
    code ec;
    bool reached{};
};

/** Fill a destination with wire::typed_reader pumped from the Bencode cursor. */
template <class T>
outcome via_cursor(T& out, std::string_view bytes,
                   wire::project_options opt = wire::project_options(),
                   be::parse_options const& input = {}) {
    outcome r;
    be::cursor native(be::as_bytes(bytes), input);
    be::adapters::wire_cursor events(native, r.ec);
    if (r.ec) {
        return r;
    }
    r.reached = true;
    wire::typed_reader<T, be::adapters::wire_binding> reader(out, opt);
    auto const status = wire::drive(events, reader, r.ec);
    // The single-root cursor checks for trailing bytes when the pump advances
    // past the last event, so a completed reader has also ended the input.
    if (!r.ec && (status != wire::drive_status::stopped || !events.done() || !reader.done())) {
        r.ec = be::errc::incomplete_document;
    }
    return r;
}

constexpr auto torrent_wire =
    "d4:infod5:filesl"
    "d6:lengthi42e4:pathl1:a3:b\0\xff"
    "ee"
    "d6:lengthi0e4:pathlee"
    "e12:piece lengthi16384ee"
    "12:piece layersd0:0:2:\0\xff"
    "1:x1:a1:y1:\xff"
    "1:zee"sv;

model::torrent sample() {
    model::torrent value;
    value.info.files = {{.path = {"a", "b\0\xff"s}, .size = 42}, {.path = {}, .size = 0}};
    value.info.piece_length = 16384;
    value.layers = {{"\xff", "z"}, {"a", "y"}, {"", ""}, {"\0\xff"s, "x"}};
    return value;
}

bool mapping_error(code const& ec) {
    return ec == be::errc::conversion_failed || ec == be::errc::type_mismatch ||
           ec == be::errc::integer_overflow;
}

/** The documented differences between the two paths, counted over the whole run. */
struct divergences {
    /** The cursor reports key order where decode_into reports a mapping error. */
    std::size_t key_order{};
    /** The cursor reports truncation where decode_into reports a mapping error. */
    std::size_t truncation{};
    /** Any other difference, which must never happen. */
    std::size_t other{};
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the run's tally
divergences tally;

/** Compare both paths on one input from the same initial destination.
    @return The native error code.
*/
template <class T>
code agree(T const& initial, std::string_view bytes) {
    T native = initial;
    T generic = initial;
    code ec;
    be::parser_for<T> parser(be::parse_options(), &native);
    auto const used = parser.write_some(false, bytes.data(), bytes.size(), ec);
    if (!ec && used != bytes.size()) {
        ec = be::errc::trailing_data;
    }
    if (!ec && !parser.done()) {
        ec = be::errc::incomplete_document;
    }
    // Check the direct conversion against the incremental parser. The latter
    // stages records, so only successful values have to compare equal.
    T direct = initial;
    auto const status = webcpp::codecs::decode_into(be::format(), bytes, direct);
    BOOST_TEST(status.error() == ec);
    if (status) {
        BOOST_TEST(direct == native);
    }
    auto const r = via_cursor(generic, bytes);
    BOOST_TEST(!ec == !r.ec);
    if (ec == r.ec) {
        // Identical errors: identical destinations, except that a root
        // collection is cleared by the native path at document start and by
        // the Wire path at its first event, which a failure can precede.
        if (r.reached || !ec) {
            BOOST_TEST(native == generic);
        } else {
            BOOST_TEST(generic == initial);
        }
        return ec;
    }
    // Documented timing difference: the native handler checks a key or a
    // string kind from its length prefix, the cursor delivers a value only
    // after the grammar accepted its whole token and the key order. Only
    // record roots diverge, and neither path commits a failed record.
    BOOST_TEST(mapping_error(ec));
    if (r.ec == be::errc::unordered_dictionary_keys || r.ec == be::errc::duplicate_dictionary_key) {
        ++tally.key_order;
    } else if (r.ec == be::errc::incomplete_document || r.ec == be::errc::incomplete_string) {
        ++tally.truncation;
    } else {
        ++tally.other;
    }
    BOOST_TEST(native == initial);
    BOOST_TEST(generic == initial);
    return ec;
}

void mapping_fixtures() {
    // The round trips of the mapping test.
    BOOST_TEST(!agree(model::torrent(), torrent_wire));
    model::torrent t{};
    BOOST_TEST(!via_cursor(t, torrent_wire).ec && t == sample());
    BOOST_TEST(!agree(model::limits(),
                      "d0:i18446744073709551615e3:k\0\xff"
                      "i-9223372036854775808ee"sv));
    model::limits l{};
    BOOST_TEST(!via_cursor(l, "d0:i18446744073709551615e3:k\0\xffi-9223372036854775808ee"sv).ec);
    BOOST_TEST((l == model::limits{(std::numeric_limits<std::int64_t>::min)(),
                                   (std::numeric_limits<std::uint64_t>::max)()}));
    BOOST_TEST(!agree(std::string{}, "3:a\0b"sv));
    BOOST_TEST(!agree(0, "i-42e"sv));
    using table = std::map<std::string, std::vector<int>, std::greater<>>;
    BOOST_TEST(!agree(table{}, "d1:ali-1ei2ee1:blee"sv));
    using index = boost::container::flat_map<std::string, model::file>;
    BOOST_TEST(!agree(index{}, "d1:xd6:lengthi1e4:pathl1:zeee"sv));

    // The error cases of the mapping test, with the same codes and destinations.
    auto const saved = sample();
    for (auto const bad : {
             "d5:fileslee"sv,
             "d5:filesle12:piece_lengthi1ee"sv,
             "d5:filesld6:lengthi256e4:pathleee12:piece lengthi1ee"sv,
             "d5:filesld6:lengthi1e4:pathli1eeee12:piece lengthi1ee"sv,
         }) {
        auto const bytes = "d4:info" + std::string(bad) + "12:piece layersdee";
        auto const ec = agree(saved, bytes);
        BOOST_TEST(ec);
        model::torrent generic = saved;
        BOOST_TEST(via_cursor(generic, bytes).ec == ec && generic == saved);
    }
    BOOST_TEST(agree(saved.layers, "d1:b0:1:a0:e"sv) == be::errc::unordered_dictionary_keys);
    BOOST_TEST(agree(saved.layers, "d0:0:0:0:e"sv) == be::errc::duplicate_dictionary_key);
    BOOST_TEST(agree(std::map<std::string, int, model::by_length>{}, "d1:ai1e1:bi2ee"sv) ==
               be::errc::sink_error);
    // A unique secondary index refuses a duplicate name in both paths.
    BOOST_TEST(agree(unique_names{}, "ld6:lengthi1e4:name1:aed6:lengthi2e4:name1:aee"sv) ==
               be::errc::sink_error);
    boost::container::vector<model::entry> const rows;
    BOOST_TEST(!agree(rows, "ld6:lengthi1e4:name1:aed6:lengthi2e4:name1:bee"sv));
}

void framing_and_spelling() {
    auto const saved = sample();
    // A record root is committed before the suffix check in both paths.
    model::entry const e{};
    BOOST_TEST(agree(e, "d6:lengthi1e4:name1:aeX"sv) == be::errc::trailing_data);
    // Truncation and noncanonical lengths.
    for (std::size_t n = 0; n < torrent_wire.size(); ++n) {
        BOOST_TEST(agree(saved, torrent_wire.substr(0, n)));
    }
    BOOST_TEST(agree(e, "d06:lengthi1e4:name1:ae"sv) == be::errc::non_canonical_encoding);
    BOOST_TEST(agree(e, "d6:lengthi-1e4:name1:ae"sv) == be::errc::integer_overflow);
    BOOST_TEST(agree(e, "d6:length1:14:name1:ae"sv) == be::errc::type_mismatch);
    BOOST_TEST(agree(e, "d6:lengthi1e4:name1:a5:otheri1ee"sv) == be::errc::conversion_failed);
    BOOST_TEST(agree(e, "d6:lengthi1ee"sv) == be::errc::conversion_failed);
    // The first byte already fails: the native path cleared the root
    // collection at document start, the Wire path never reached it.
    std::vector<std::string> const kept{"old"};
    BOOST_TEST(agree(kept, "x"sv) == be::errc::invalid_token);
    BOOST_TEST(agree(kept, ""sv) == be::errc::incomplete_document);
}

void key_order_divergence() {
    // The native structural reader leaves key order to the record handler,
    // which reports a mismatched name. The cursor is a strict stable reader
    // like the views, so it reports the order itself. Only the cursor
    // reader stages a record in this comparison.
    model::entry const initial{.name = "keep", .length = 7};
    for (auto [bytes, grammar] : {
             std::pair{"d4:name1:a6:lengthi1ee"sv, be::errc::unordered_dictionary_keys},
             std::pair{"d6:lengthi1e6:lengthi2e4:name1:ae"sv, be::errc::duplicate_dictionary_key},
         }) {
        model::entry native = initial;
        model::entry generic = initial;
        code ec;
        ec = webcpp::codecs::decode_into(be::format(), bytes, native).error();
        BOOST_TEST(ec == be::errc::conversion_failed);
        BOOST_TEST(native.name == initial.name);
        BOOST_TEST_EQ(native.length, grammar == be::errc::duplicate_dictionary_key ? 1U : 7U);
        BOOST_TEST(
            webcpp::codecs::decode_into(be::format(), "d6:lengthi7e4:name4:keepe"sv, native));
        BOOST_TEST(native == initial);
        BOOST_TEST(via_cursor(generic, bytes).ec == grammar && generic == initial);
        auto const doc = be::views::parse_view(be::as_bytes(bytes));
        BOOST_TEST(!doc && doc.error().code == grammar);
    }
}

void open_records() {
    // Only the Wire path offers to skip unknown keys; the subtree is still validated.
    model::entry out{};
    auto const bytes = "d5:extrali1ed0:0:ee6:lengthi3e4:name1:ae"sv;
    BOOST_TEST(via_cursor(out, bytes).ec == be::errc::conversion_failed);
    auto const r = via_cursor(out, bytes, {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(!r.ec && out == (model::entry{"a", 3}));
    auto const bad = via_cursor(out, "d5:extrad1:b0:1:a0:e6:lengthi3e4:name1:ae"sv,
                                {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(bad.ec == be::errc::unordered_dictionary_keys);
}

void sequence_of_roots() {
    // One typed reader per root of a sequence.
    auto const bytes = "d6:lengthi1e4:name1:aed6:lengthi2e4:name1:be"sv;
    be::cursor native(be::as_bytes(bytes), be::parse_options(), be::cursor_mode::sequence);
    code ec;
    be::adapters::wire_cursor events(native, ec);
    std::vector<model::entry> rows;
    while (!ec && !events.done()) {
        model::entry row{};
        wire::typed_reader<model::entry, be::adapters::wire_binding> reader(row);
        if (wire::drive(events, reader, ec) == wire::drive_status::stopped && reader.done()) {
            rows.push_back(row);
        }
    }
    BOOST_TEST(!ec);
    BOOST_TEST((rows == std::vector<model::entry>{{"a", 1}, {"b", 2}}));
}

std::string random_bytes(std::mt19937_64& rng, std::size_t max) {
    std::string s(rng() % (max + 1), '\0');
    for (auto& c : s) {
        c = static_cast<char>(rng() % 4 == 0 ? rng() % 256 : 'a' + (rng() % 3));
    }
    return s;
}

void generated_and_mutated() {
    // Deterministic corpus, seed 0x5eedb0de: serialize, then read both ways.
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp): reproducible
    std::mt19937_64 rng(0x5eedb0de);
    std::size_t mutations = 0;
    for (int trial = 0; trial != 200; ++trial) {
        model::torrent value;
        value.info.piece_length = static_cast<unsigned>(rng());
        for (auto n = rng() % 4; n != 0; --n) {
            model::file f;
            f.size = static_cast<std::uint8_t>(rng());
            for (auto k = rng() % 3; k != 0; --k) {
                f.path.push_back(random_bytes(rng, 6));
            }
            value.info.files.push_back(f);
        }
        for (auto n = rng() % 4; n != 0; --n) {
            // Named steps fix the order of the generator calls on every compiler.
            auto key = random_bytes(rng, 3);
            auto mapped = random_bytes(rng, 5);
            value.layers.emplace(std::move(key), std::move(mapped));
        }
        code ec;
        auto const bytes = test_support::take(
            webcpp::codecs::encode(be::format(), value, webcpp::codecs::tokens::return_string), ec);
        if (!BOOST_TEST(!ec)) {
            return;
        }
        model::torrent native{};
        model::torrent generic{};
        ec = webcpp::codecs::decode_into(be::format(), bytes, native).error();
        BOOST_TEST(!ec && native == value);
        BOOST_TEST(!via_cursor(generic, bytes).ec && generic == value);
        // A few deterministic single-byte replacements of each document.
        for (int m = 0; m != 8 && !bytes.empty(); ++m) {
            auto copy = bytes;
            copy[rng() % copy.size()] = static_cast<char>(rng() % 256);
            // agree() checks both paths; a replacement may or may not break the document.
            std::ignore = agree(value, copy);
            ++mutations;
        }
    }
    // Every replacement of every byte of the fixture.
    std::string bytes(torrent_wire);
    auto const saved = sample();
    for (auto& c : bytes) {
        auto const old = c;
        for (int v = 0; v != 256; ++v) {
            c = static_cast<char>(v);
            std::ignore = agree(saved, bytes);
            ++mutations;
        }
        c = old;
    }
    BOOST_TEST(mutations > 256 * torrent_wire.size());
}

void divergence_counts() {
    // The fixtures, the seeded corpus and the replacements above diverge
    // only in the documented ways, this many times. A change in either
    // reader that moves a check shows up here.
    BOOST_TEST_EQ(tally.key_order, 459u);
    BOOST_TEST_EQ(tally.truncation, 39u);
    BOOST_TEST_EQ(tally.other, 0u);
}

void inspection_policy() {
    // A cursor with parsing_mode::inspect accepts a redundant length zero.
    // Every typed path refuses it: decode_into rejects the policy, projection
    // rejects the flagged subtree and the Wire adapter rejects the string.
    be::parse_options inspect;
    inspect.policy = be::parsing_mode::inspect;
    model::entry const initial{.name = "keep", .length = 7};
    for (auto [bytes, at] : {
             std::pair{"d06:lengthi1e4:name1:ae"sv, 1u},
             std::pair{"d6:lengthi1e4:name01:ae"sv, 18u},
         }) {
        auto native = initial;
        code ec;
        ec = webcpp::codecs::decode_into(
                 be::format{
                     .limits = inspect.limits,
                     .mode = inspect.mode,
                     .policy = inspect.policy,
                 },
                 bytes, native)
                 .error();
        BOOST_TEST(ec == be::errc::invalid_argument && native == initial);
        auto doc = be::views::inspect_view(be::as_bytes(bytes));
        BOOST_TEST(doc.has_value());
        if (doc) {
            auto projected = initial;
            be::adapters::project(doc->root(), projected, ec);
            BOOST_TEST(ec == be::errc::non_canonical_encoding && projected == initial);
        }
        auto generic = initial;
        auto const r = via_cursor(generic, bytes, wire::project_options(), inspect);
        BOOST_TEST(r.ec == be::errc::non_canonical_encoding && generic == initial);
        // The strict cursor fails at the same string with the same code.
        auto strict = initial;
        BOOST_TEST(via_cursor(strict, bytes).ec == be::errc::non_canonical_encoding);
        be::cursor flagged(be::as_bytes(bytes), inspect);
        be::adapters::wire_cursor events(flagged, ec);
        while (!events.done()) {
            events.next(ec);
        }
        BOOST_TEST(ec == be::errc::non_canonical_encoding && events.failure().has_value());
        if (auto const d = events.failure()) {
            BOOST_TEST(d->offset.value == at && d->consumed == at);
        }
        be::cursor plain(be::as_bytes(bytes));
        be::adapters::wire_cursor checked(plain, ec);
        while (!checked.done()) {
            checked.next(ec);
        }
        BOOST_TEST(checked.failure().has_value());
        if (auto const d = checked.failure()) {
            BOOST_TEST(d->offset.value == at);
        }
    }
    // Canonical input reads the same under both policies.
    model::entry out{};
    BOOST_TEST(!via_cursor(out, "d6:lengthi1e4:name1:ae"sv, wire::project_options(), inspect).ec);
    BOOST_TEST((out == model::entry{"a", 1}));
}
}  // namespace

int main() {
    mapping_fixtures();
    framing_and_spelling();
    key_order_divergence();
    open_records();
    sequence_of_roots();
    generated_and_mutated();
    divergence_counts();
    inspection_policy();
    return boost::report_errors();
}
