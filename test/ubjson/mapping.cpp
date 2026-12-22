// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The Wire mapping of UBJSON: the shared file_entry and manifest through
// decode_into, parser_for at every split, a cursor driving the typed reader,
// projection from parse_view and codecs::encode. Exact bytes, closed records,
// integer and high-precision conversions, text versus binary, floats,
// Boost.Container and Boost.MultiIndex destinations, and the agreement of
// every input path on values and errors.

#include <webcpp/data_formats/ubjson/codecs.hpp>
#include "../support/result.hpp"

#include "model.hpp"

#include <boost/container/vector.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/ordered_index.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <deque>
#include <forward_list>
#include <limits>
#include <map>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace test;
using model::file_entry;
using model::manifest;
namespace wire = webcpp::wire;
namespace mi = boost::multi_index;

constexpr std::size_t any_offset = static_cast<std::size_t>(-1);

/** Every input path reads the same value, or fails with the same error;
    parser_for at every split and the cursor also report it at the same
    offset, which equals `at` when given. */
template <class T>
void agree(char const* id, bytes const& in, T const& expected, code want = {},
           wire::project_options p = {}, std::size_t at = any_offset) {
    auto const whole = read_parse<T>(in, {}, p);
    auto const pulled = read_cursor<T>(in, {}, p);
    auto const viewed = read_view<T>(in, {}, p);
    auto const single = read_split<T>(in, 0, {}, p);
    bool ok = BOOST_TEST_EQ(whole.error, want);
    ok = BOOST_TEST_EQ(pulled.error, want) && ok;
    ok = BOOST_TEST_EQ(viewed.error, want) && ok;
    if (!want) {
        ok = BOOST_TEST(whole.value == expected) && ok;
        ok = BOOST_TEST(pulled.value == expected) && ok;
        ok = BOOST_TEST(viewed.value == expected) && ok;
    } else {
        ok = BOOST_TEST_EQ(pulled.offset, single.offset) && ok;
        if (at != any_offset) {
            ok = BOOST_TEST_EQ(single.offset, at) && ok;
        }
    }
    for (std::size_t k = 0; k <= in.size(); ++k) {
        auto const split = read_split<T>(in, k, {}, p);
        ok = BOOST_TEST_EQ(split.error, want) && ok;
        if (!want) {
            ok = BOOST_TEST(split.value == expected) && ok;
        } else {
            ok = BOOST_TEST_EQ(split.offset, single.offset) && ok;
        }
    }
    if (!ok) {
        std::println("case {}", id);
    }
}

void exact_bytes() {
    code ec;
    file_entry const entry{.name = "demo", .size = 42};
    BOOST_TEST_EQ(
        to_hex(ub::as_bytes(test_support::take(
            webcpp::codecs::encode(ub::format(), entry, webcpp::codecs::tokens::return_string),
            ec))),
        entry_hex);
    BOOST_TEST(!ec);
    manifest const m{.files = {entry}, .tags = {{"k", "v"}}};
    BOOST_TEST_EQ(
        to_hex(ub::as_bytes(test_support::take(
            webcpp::codecs::encode(ub::format(), m, webcpp::codecs::tokens::return_string), ec))),
        manifest_hex());
    BOOST_TEST(!ec);
    // The mission fixture: binary data is the optimized uint8 array.
    std::vector<std::byte> const binary{std::byte{1}, std::byte{2}};
    BOOST_TEST_EQ(
        to_hex(ub::as_bytes(test_support::take(
            webcpp::codecs::encode(ub::format(), binary, webcpp::codecs::tokens::return_string),
            ec))),
        "5b 24 55 23 55 02 01 02");
    // Numbers are not binary: a vector of uint8_t is a counted array of U values.
    std::vector<std::uint8_t> const numbers{1, 2};
    BOOST_TEST_EQ(
        to_hex(ub::as_bytes(test_support::take(
            webcpp::codecs::encode(ub::format(), numbers, webcpp::codecs::tokens::return_string),
            ec))),
        "5b 23 55 02 55 01 55 02");
    // A range without a known size is unsized.
    std::forward_list<int> const unsized_source{7};
    BOOST_TEST_EQ(to_hex(ub::as_bytes(test_support::take(
                      webcpp::codecs::encode(ub::format(), unsized_source,
                                             webcpp::codecs::tokens::return_string),
                      ec))),
                  "5b 55 07 5d");
    std::deque<int> const sized_source{7};
    BOOST_TEST_EQ(to_hex(ub::as_bytes(test_support::take(
                      webcpp::codecs::encode(ub::format(), sized_source,
                                             webcpp::codecs::tokens::return_string),
                      ec))),
                  "5b 23 55 01 55 07");
    BOOST_TEST_EQ(to_hex(ub::as_bytes(test_support::take(
                      webcpp::codecs::encode(ub::format(), std::vector<std::byte>{},
                                             webcpp::codecs::tokens::return_string),
                      ec))),
                  "5b 24 55 23 55 00");
}

void round_trips() {
    file_entry const entry{.name = "demo", .size = 42};
    agree("entry", hex(entry_hex), entry);
    manifest const m{
        .files =
            {
                entry,
                {.name = "", .size = 0},
                {.name = "\xc3\xa9t\xc3\xa9", .size = 1ULL << 40U},
            },
        .tags = {{"k", "v"}, {"", "empty key"}, {"N", "no-op letter"}},
    };
    code ec;
    auto const bytes_m = test_support::take(
        webcpp::codecs::encode(ub::format(), m, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(!ec);
    agree("manifest", bytes(ub::as_bytes(bytes_m).begin(), ub::as_bytes(bytes_m).end()), m);
    agree("manifest fixture", hex(manifest_hex()),
          manifest{.files = {entry}, .tags = {{"k", "v"}}});
    // The fixture reads as binary and as numbers.
    auto const fixture = hex("5b 24 55 23 55 02 01 02");
    agree("fixture bytes", fixture, std::vector<std::byte>{std::byte{1}, std::byte{2}});
    agree("fixture ints", fixture, std::vector<int>{1, 2});
    agree("fixture u8", fixture, std::vector<std::uint8_t>{1, 2});
}

/** Observe the actual blocks offered to a typed visitor at the parser boundary. */
struct observed_bytes {
    ub::adapters::typed_reader<bytes> reader;
    std::size_t blocks{};
    std::size_t integers{};

    [[nodiscard]] bool accepts_bytes() const noexcept { return reader.accepts_bytes(); }

    wire::flow operator()(wire::event const& e, code& ec) {
        if (e.kind == wire::event_kind::bytes) {
            ++blocks;
        } else if (e.kind == wire::event_kind::integer) {
            ++integers;
        }
        auto const action = reader(e, ec);
        return e.kind == wire::event_kind::bytes ? wire::flow::stop : action;
    }
};

void bulk_bytes() {
    auto input = hex("5b 24 55 23 49 04 00");
    input.resize(input.size() + 1024, std::byte{0xff});
    input.push_back(std::byte{0x5a});
    bytes out;
    ub::basic_parser<ub::adapters::wire_handler<observed_bytes>> reader(
        ub::parse_options(), observed_bytes{.reader = ub::adapters::typed_reader<bytes>(out)});
    auto const& observer = reader.handler().visitor();
    code ec;
    auto const data = ub::byte_view(input);
    BOOST_TEST_EQ(reader.write_some(true, data.first(7), ec), 7u);
    BOOST_TEST_EQ(reader.write_some(true, data.subspan(7, 512), ec), 512u);
    BOOST_TEST_EQ(reader.write_some(false, data.subspan(519), ec), 512u);
    // Pausing at the last block leaves the array end to the next call, without consuming a suffix.
    BOOST_TEST(!ec && !reader.done() && reader.handler().paused());
    BOOST_TEST_EQ(reader.write_some(false, data.last(1), ec), 0u);
    BOOST_TEST(!ec && reader.done());
    BOOST_TEST_EQ(observer.blocks, 2u);
    BOOST_TEST_EQ(observer.integers, 0u);
    BOOST_TEST(out == bytes(1024, std::byte{0xff}));
    agree("empty bytes", hex("5b 24 55 23 55 00"), bytes{});
    agree("truncated bytes", hex("5b 24 55 23 55 03 00 ff"), bytes{}, ub::errc::incomplete, {}, 8);
    auto const counted = hex("5b 24 55 23 55 03 00 ff 80");
    ub::parse_options options;
    options.limits.max_values = 4;
    options.limits.max_document_size = counted.size();
    ub::parser_for<bytes> exact(options, &out);
    BOOST_TEST_EQ(exact.write_some(false, counted, ec), counted.size());
    BOOST_TEST(!ec && exact.done() && out == hex("00 ff 80"));
    --options.limits.max_document_size;
    ub::parser_for<bytes> tight(options, &out);
    BOOST_TEST_EQ(tight.write_some(false, counted, ec), counted.size() - 1);
    BOOST_TEST(ec == ub::errc::document_limit_exceeded);
    BOOST_TEST_EQ(tight.error_offset(), counted.size() - 1);
    BOOST_TEST(out == hex("00 ff"));
    BOOST_TEST_EQ(tight.write_some(false, counted, ec), 0u);
    BOOST_TEST(ec == ub::errc::document_limit_exceeded);
}

void other_encodings_of_the_same_values() {
    file_entry const entry{.name = "demo", .size = 42};
    // Unsized object, keys in another order, no-op bytes, a non-minimal length marker.
    agree("unsized",
          hex("7b 4e 55 06 6c 65 6e 67 74 68 4c 00 00 00 00 00 00 00 2a 4e 69 04 6e 61 6d 65 4e "
              "53 69 04 64 65 6d 6f 7d"),
          entry);
    // The length as a high-precision number: by value, never rounded.
    agree("hp fraction length",
          hex("7b 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 06 6c 65 6e 67 74 68 48 55 04 34 2e 32 "
              "31 7d"),
          entry, ub::errc::unsupported_value);
    agree("hp exponent",
          hex("7b 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 06 6c 65 6e 67 74 68 48 55 05 34 2e 32 "
              "65 31 7d"),
          entry);
    // A char is a one-character text.
    agree("char name", hex("7b 55 04 6e 61 6d 65 43 61 55 06 6c 65 6e 67 74 68 55 01 7d"),
          file_entry{.name = "a", .size = 1});
    // Optimized containers into dynamic destinations.
    agree("typed object", hex("7b 24 69 23 55 02 55 01 61 ff 55 01 62 01"),
          std::map<std::string, int>{{"a", -1}, {"b", 1}});
    agree("typed null map", hex("7b 24 5a 23 55 01 55 01 61"), std::map<std::string, int>{},
          ub::errc::type_mismatch);
    agree("typed bools", hex("5b 24 54 23 55 03"), std::deque<bool>{true, true, true});
    agree("typed strings", hex("5b 24 53 23 55 02 55 01 61 55 00"),
          std::vector<std::string>{"a", ""});
    agree("nested typed", hex("5b 24 5b 23 55 02 24 55 23 55 01 07 5d"),
          std::vector<std::vector<std::byte>>{{std::byte{7}}, {}});
    // Any array of integers from 0 to 255 is binary data on input.
    agree("untyped binary", hex("5b 55 01 69 02 49 00 ff 5d"),
          std::vector<std::byte>{std::byte{1}, std::byte{2}, std::byte{255}});
    agree("binary out of range", hex("5b 55 01 49 01 00 5d"), std::vector<std::byte>{},
          ub::errc::integer_overflow);
    agree("binary negative", hex("5b 69 ff 5d"), std::vector<std::byte>{},
          ub::errc::integer_overflow);
    agree("binary of nulls", hex("5b 24 5a 23 55 02"), std::vector<std::byte>{},
          ub::errc::type_mismatch);
}

void closed_records() {
    file_entry const none{};
    agree("missing", hex("7b 23 55 01 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f"), none,
          ub::errc::missing_field, {}, 0);
    auto const extra = hex(
        "7b 23 55 03 55 04 6e 61 6d 65 53 55 01 61 55 05 65 78 74 72 61 5b 55 01 7b 7d 5d 55 06 6c "
        "65 6e 67 74 68 55 03");
    agree("unknown", extra, none, ub::errc::unknown_field, {}, 14);
    agree("ignored", extra, file_entry{.name = "a", .size = 3}, {},
          {.unknown = wire::unknown_keys::ignore});
    agree("duplicate",
          hex("7b 55 04 6e 61 6d 65 53 55 01 61 55 04 6e 61 6d 65 53 55 01 62 55 06 6c 65 6e 67 74 "
              "68 55 03 7d"),
          none, ub::errc::duplicate_key);
    agree("record from array", hex("5b 5d"), none, ub::errc::type_mismatch);
    agree("name from integer", hex("7b 55 04 6e 61 6d 65 55 01 55 06 6c 65 6e 67 74 68 55 03 7d"),
          none, ub::errc::type_mismatch, {}, 7);
    // A parser stages its record. Direct decoding reuses fields and can leave a prefix.
    file_entry kept{.name = "keep", .size = 7};
    code ec;
    auto const missing = hex("7b 23 55 01 55 04 6e 61 6d 65 53 55 01 61");
    ub::parser_for<file_entry> staged(ub::parse_options(), &kept);
    staged.write_some(false, missing, ec);
    BOOST_TEST(ec == ub::errc::missing_field);
    BOOST_TEST((kept == file_entry{"keep", 7}));
    BOOST_TEST(webcpp::codecs::decode_into(ub::format(), missing, kept).error() ==
               ub::errc::missing_field);
    BOOST_TEST((kept == file_entry{"a", 7}));
    BOOST_TEST(webcpp::codecs::decode_into(ub::format(), hex(entry_hex), kept).has_value());
    BOOST_TEST((kept == file_entry{"demo", 42}));
    // A malformed input is reported by the grammar, not as a mapping error.
    agree("truncated", hex("7b 23 55 02 55 04 6e 61 6d 65 53 55 04 64 65"), none,
          ub::errc::incomplete, {}, 15);
    // Also when the destination refuses the malformed value: a refusal of a
    // fragment waits for the value's last fragment, so no split reports it.
    std::string const length_key = "7b 23 55 02 55 06 6c 65 6e 67 74 68 ";
    agree("refused and truncated", hex(length_key + "53 55 05 68 65"), none, ub::errc::incomplete,
          {}, 17);
    agree("refused and bad utf8", hex(length_key + "53 55 03 68 65 ff"), none,
          ub::errc::invalid_utf8, {}, 17);
    agree("refused", hex(length_key + "53 55 02 68 65 55 04 6e 61 6d 65 53 55 01 61"), none,
          ub::errc::type_mismatch, {}, 12);
    agree("root refused and truncated", hex("53 55 03 61 62"), std::vector<std::byte>{},
          ub::errc::incomplete, {}, 5);
    agree("root refused", hex("53 55 03 61 62 63"), std::vector<std::byte>{},
          ub::errc::type_mismatch, {}, 0);
    agree("trailing", hex(std::string(entry_hex) + " 5a"), none, ub::errc::trailing_data, {}, 27);
    agree("trailing no-op", hex(std::string(entry_hex) + " 4e 4e"),
          file_entry{.name = "demo", .size = 42});
}

struct small {
    std::uint8_t u8{};
    std::int16_t i16{};
    bool operator==(small const&) const = default;
};
BOOST_DESCRIBE_STRUCT(small, (), (u8, i16))

struct wide {
    std::int64_t s{};
    std::uint64_t u{};
    bool operator==(wide const&) const = default;
};
BOOST_DESCRIBE_STRUCT(wide, (), (s, u))

void integers() {
    agree("fits", hex("7b 55 02 75 38 55 ff 55 03 69 31 36 49 80 00 7d"),
          small{.u8 = 255, .i16 = -32768});
    agree("u8 overflow", hex("7b 55 02 75 38 49 01 00 55 03 69 31 36 55 00 7d"), small{},
          ub::errc::integer_overflow);
    agree("u8 negative", hex("7b 55 02 75 38 69 ff 55 03 69 31 36 55 00 7d"), small{},
          ub::errc::integer_overflow);
    agree("i16 overflow", hex("7b 55 02 75 38 55 00 55 03 69 31 36 6c 00 00 80 00 7d"), small{},
          ub::errc::integer_overflow);
    agree("bool is not an integer", hex("7b 55 02 75 38 54 55 03 69 31 36 55 00 7d"), small{},
          ub::errc::type_mismatch);
    agree("float is not an integer", hex("7b 55 02 75 38 64 3f 80 00 00 55 03 69 31 36 55 00 7d"),
          small{}, ub::errc::type_mismatch);
    // The extremes, through H beyond the int64 range.
    // The parentheses keep windows.h's min and max macros out.
    // NOLINTBEGIN(readability-redundant-parentheses)
    wide const w{
        .s = (std::numeric_limits<std::int64_t>::min)(),
        .u = (std::numeric_limits<std::uint64_t>::max)(),
    };
    // NOLINTEND(readability-redundant-parentheses)
    code ec;
    auto const out = test_support::take(
        webcpp::codecs::encode(ub::format(), w, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(to_hex(ub::as_bytes(out)),
                  "7b 23 55 02 55 01 73 4c 80 00 00 00 00 00 00 00 55 01 75 48 55 14 31 38 34 34 "
                  "36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 35");
    agree("extremes", bytes(ub::as_bytes(out).begin(), ub::as_bytes(out).end()), w);
    // 2^64 does not fit; 2^63 does not fit int64; H spellings convert by value.
    agree("u64 beyond",
          hex("7b 55 01 73 55 00 55 01 75 48 55 14 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 "
              "31 36 31 36 7d"),
          wide{}, ub::errc::integer_overflow);
    agree("s64 beyond",
          hex("7b 55 01 73 48 55 13 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 30 38 55 01 "
              "75 55 00 7d"),
          wide{}, ub::errc::integer_overflow);
    agree("hp exponent integral",
          hex("7b 55 01 73 48 55 04 2d 31 65 33 55 01 75 48 55 03 31 2e 30 7d"),
          wide{.s = -1000, .u = 1});
    agree("hp fraction", hex("7b 55 01 73 48 55 03 30 2e 35 55 01 75 55 00 7d"), wide{},
          ub::errc::unsupported_value);
    agree("hp negative zero into unsigned", hex("7b 55 01 73 55 00 55 01 75 48 55 02 2d 30 7d"),
          wide{.s = 0, .u = 0});
    agree("hp negative into unsigned", hex("7b 55 01 73 55 00 55 01 75 48 55 02 2d 31 7d"), wide{},
          ub::errc::integer_overflow);
}

struct reals {
    float f{};
    double d{};

    bool operator==(reals const& o) const {
        return std::bit_cast<std::uint32_t>(f) == std::bit_cast<std::uint32_t>(o.f) &&
               std::bit_cast<std::uint64_t>(d) == std::bit_cast<std::uint64_t>(o.d);
    }
};
BOOST_DESCRIBE_STRUCT(reals, (), (f, d))

void floats() {
    code ec;
    reals const r{.f = 1.5f, .d = -0.0};
    auto const out = test_support::take(
        webcpp::codecs::encode(ub::format(), r, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST_EQ(to_hex(ub::as_bytes(out)),
                  "7b 23 55 02 55 01 66 64 3f c0 00 00 55 01 64 44 80 00 00 00 00 00 00 00");
    agree("widths", bytes(ub::as_bytes(out).begin(), ub::as_bytes(out).end()), r);
    // float takes D when exact; double takes d widened exactly.
    agree("narrow exact", hex("7b 55 01 66 44 3f f8 00 00 00 00 00 00 55 01 64 64 3f c0 00 00 7d"),
          reals{.f = 1.5f, .d = 1.5});
    agree("narrow inexact",
          hex("7b 55 01 66 44 3f b9 99 99 99 99 99 9a 55 01 64 64 3f c0 00 00 7d"), reals{},
          ub::errc::unsupported_value);
    agree("narrow too large",
          hex("7b 55 01 66 44 7f ef ff ff ff ff ff ff 55 01 64 64 3f c0 00 00 7d"), reals{},
          ub::errc::unsupported_value);
    // NaN payloads survive, also a signaling NaN widened from d.
    reals const nan{
        .f = std::bit_cast<float>(0x7fa00001U),
        .d = std::bit_cast<double>(0x7ff4000000000001ULL),
    };
    ub::encode_options keep;
    keep.non_finite = ub::non_finite::preserve;
    auto const nan_out =
        test_support::take(webcpp::codecs::encode(ub::format{.output = keep}, nan,
                                                  webcpp::codecs::tokens::return_string),
                           ec);
    BOOST_TEST(!ec);
    agree("nan payload", bytes(ub::as_bytes(nan_out).begin(), ub::as_bytes(nan_out).end()), nan);
    agree("nan widened", hex("7b 55 01 66 64 7f a0 00 01 55 01 64 64 7f a0 00 01 7d"),
          reals{
              .f = std::bit_cast<float>(0x7fa00001U),
              .d = std::bit_cast<double>(0x7ff4000020000000ULL),
          });
    agree("nan payload lost",
          hex("7b 55 01 66 44 7f f4 00 00 00 00 00 01 55 01 64 64 7f a0 00 01 7d"), reals{},
          ub::errc::unsupported_value);
    // Non-finite values are refused by default: Draft 12 would write null for infinity.
    auto const non_finite =
        webcpp::codecs::encode(ub::format(), nan, webcpp::codecs::tokens::return_string);
    BOOST_TEST(!non_finite && non_finite.error() == ub::errc::unsupported_value);
    agree("integer is not a float", hex("7b 55 01 66 55 01 55 01 64 64 3f c0 00 00 7d"), reals{},
          ub::errc::type_mismatch);
}

void text_and_binary() {
    agree("text from binary", hex("5b 24 55 23 55 01 61"), std::string{}, ub::errc::type_mismatch);
    agree("binary from text", hex("53 55 01 61"), std::vector<std::byte>{},
          ub::errc::type_mismatch);
    agree("text from hp", hex("48 55 01 31"), std::string{}, ub::errc::type_mismatch);
    agree("text", hex("53 55 03 61 00 62"), std::string("a\0b", 3));
    agree("bad utf8", hex("53 55 01 ff"), std::string{}, ub::errc::invalid_utf8);
    auto const invalid_text = webcpp::codecs::encode(ub::format(), std::string("\xff"),
                                                     webcpp::codecs::tokens::return_string);
    BOOST_TEST(!invalid_text && invalid_text.error() == ub::errc::invalid_utf8);
    std::map<std::string, int> const bad_key{{"\xc0\x80", 1}};
    auto const invalid_key =
        webcpp::codecs::encode(ub::format(), bad_key, webcpp::codecs::tokens::return_string);
    BOOST_TEST(!invalid_key && invalid_key.error() == ub::errc::invalid_utf8);
}

using unique_names = mi::multi_index_container<
    file_entry,
    mi::indexed_by<mi::sequenced<>,
                   mi::ordered_unique<mi::member<file_entry, std::string, &file_entry::name>>>>;

void destinations() {
    auto const two =
        hex("5b 23 55 02 " + std::string(entry_hex) +
            " 7b 23 55 02 55 04 6e 61 6d 65 53 55 01 78 55 06 6c 65 6e 67 74 68 55 07");
    boost::container::vector<file_entry> const want{
        {.name = "demo", .size = 42},
        {.name = "x", .size = 7},
    };
    agree("boost vector", two, want);
    unique_names names;
    names.push_back({.name = "demo", .size = 42});
    names.push_back({.name = "x", .size = 7});
    agree("multi index", two, names);
    auto const repeated =
        hex("5b 23 55 02 " + std::string(entry_hex) + " " + std::string(entry_hex));
    agree("multi index duplicate", repeated, unique_names{}, ub::errc::sink_rejected);
    // A sequence root keeps the complete prefix.
    unique_names partial;
    code ec;
    ec = webcpp::codecs::decode_into(ub::format(), repeated, partial).error();
    BOOST_TEST(ec == ub::errc::sink_rejected);
    BOOST_TEST_EQ(partial.size(), 1u);
    // Serializing the containers gives the same bytes as a std::vector.
    BOOST_TEST_EQ(
        test_support::take(
            webcpp::codecs::encode(ub::format(), names, webcpp::codecs::tokens::return_string), ec),
        test_support::take(
            webcpp::codecs::encode(ub::format(), std::vector<file_entry>(want.begin(), want.end()),
                                   webcpp::codecs::tokens::return_string),
            ec));
    // A dynamic map refuses a repeated key.
    agree("map duplicate", hex("7b 55 01 61 55 01 55 01 61 55 02 7d"), std::map<std::string, int>{},
          ub::errc::sink_rejected);
}

void incremental_parser() {
    // One-byte writes, then reset for a second root into the same destination.
    auto const in = hex(manifest_hex());
    manifest out;
    ub::parser_for<manifest> p(ub::parse_options{}, &out);
    code ec;
    std::size_t used = 0;
    for (std::size_t i = 0; i < in.size() && !ec && !p.done(); ++i) {
        used += p.write_some(true, ub::byte_view(in).subspan(i, 1), ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(used, in.size());
    BOOST_TEST((out == manifest{{{"demo", 42}}, {{"k", "v"}}}));
    p.reset();
    auto const second = hex("7b 23 55 02 55 05 66 69 6c 65 73 5b 5d 55 04 74 61 67 73 7b 7d");
    p.write_some(false, second, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(out == manifest{});
    // A fragmented high-precision number is joined before conversion.
    wide w;
    ub::parser_for<wide> q(ub::parse_options{}, &w);
    auto const hp = hex("7b 55 01 73 48 55 04 2d 31 65 33 55 01 75 48 55 03 31 2e 30 7d");
    for (std::size_t i = 0; i < hp.size() && !ec; ++i) {
        q.write_some(i + 1 < hp.size(), ub::byte_view(hp).subspan(i, 1), ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST((w == wide{-1000, 1}));
    // A null destination is an argument error.
    ub::parser_for<wide> none(ub::parse_options{}, static_cast<wide*>(nullptr));
    none.write_some(false, hp, ec);
    BOOST_TEST(ec == ub::errc::invalid_argument);
    BOOST_TEST_EQ(none.error_offset(), 0u);
}

#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
void throwing() {
    file_entry e;
    BOOST_TEST_THROWS(webcpp::codecs::decode_into(ub::format(), hex("5b 5d"), e).value(),
                      boost::system::system_error);
    webcpp::codecs::decode_into(ub::format(), hex(entry_hex), e).value();
    BOOST_TEST((e == file_entry{"demo", 42}));
    auto const text =
        webcpp::codecs::encode(ub::format(), e, webcpp::codecs::tokens::return_string).value();
    webcpp::codecs::decode_into(ub::format(), text, e).value();
    BOOST_TEST_THROWS((void)webcpp::codecs::encode(ub::format(), std::string("\xff"),
                                                   webcpp::codecs::tokens::return_string)
                          .value(),
                      boost::system::system_error);
    auto const in = hex(entry_hex);
    auto doc = ub::parse_view(in);
    file_entry p;
    ub::adapters::project(doc->root(), p);
    BOOST_TEST(p == e);
    std::vector<int> wrong;
    BOOST_TEST_THROWS(ub::adapters::project(doc->root(), wrong), boost::system::system_error);
    // An explicitly sized view preserves interior zero bytes.
    std::string s;
    webcpp::codecs::decode_into(ub::format(),
                                std::string_view("S\x55\x03"
                                                 "a\0b",
                                                 6),
                                s)
        .value();
    BOOST_TEST_EQ(s, std::string("a\0b", 3));
}
#endif

}  // namespace

int main() {
    exact_bytes();
    round_trips();
    other_encodings_of_the_same_values();
    bulk_bytes();
    closed_records();
    integers();
    floats();
    text_and_binary();
    destinations();
    incremental_parser();
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    throwing();
#endif
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
