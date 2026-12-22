// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared Wire schema applied to CBOR through the push writer and lazy view
// projection: profile key orders, text versus byte strings, integer and byte
// keys, tags, float widths, closed records, lazy error timing, preserved map
// keys and destination containers that refuse entries.

#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/views/item.hpp>

#include "wire_model.hpp"

#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/multi_index/hashed_index.hpp>
#include <boost/multi_index/identity.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <forward_list>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;
namespace wire = webcpp::wire;
using boost::system::error_code;
using wire_test::hex;

namespace {
namespace local {
struct sample {
    std::int8_t small{};
    double ratio{};
    bool flag{};
    std::vector<std::byte> blob{};
    std::vector<std::int64_t> numbers{};
    std::map<std::int64_t, std::string> by_id{};
    bool operator==(sample const&) const = default;
};
BOOST_DESCRIBE_STRUCT(sample, (), (small, ratio, flag, blob, numbers, by_id))

struct invalid_key {
    int value{};
};
BOOST_DESCRIBE_STRUCT(invalid_key, (), (value))

struct renamed {
    int a{};
    bool operator==(renamed const&) const = default;
};
BOOST_DESCRIBE_STRUCT(renamed, (), (a))

struct floats {
    float narrow{};
    double wide{};
};
BOOST_DESCRIBE_STRUCT(floats, (), (narrow, wide))

struct text_only {
    std::string text{};
};
BOOST_DESCRIBE_STRUCT(text_only, (), (text))

struct empty_record {};
BOOST_DESCRIBE_STRUCT(empty_record, (), ())

using unique_names = boost::multi_index_container<
    std::string, boost::multi_index::indexed_by<
                     boost::multi_index::sequenced<>,
                     boost::multi_index::hashed_unique<boost::multi_index::identity<std::string>>>>;

// The analysis flags the special members of the Boost containers, which may allocate.
struct catalog {  // NOLINT(bugprone-exception-escape)
    boost::container::vector<model::file_entry> entries{};
    unique_names names{};
};
BOOST_DESCRIBE_STRUCT(catalog, (), (entries, names))
}  // namespace local
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&local::renamed::a> = "shared";
template <>
inline constexpr std::string_view
    webcpp::data_formats::cbor::adapters::field_name<&local::renamed::a> = "cbor";

template <>
inline constexpr std::string_view webcpp::wire::field_name<&local::invalid_key::value> = "\xc3";
static_assert(!cbor::adapters::wire_source<std::vector<local::invalid_key>>);
static_assert(!cbor::adapters::wire_destination<local::invalid_key>);
static_assert(cbor::adapters::wire_source<model::manifest>);
static_assert(cbor::adapters::wire_destination<model::manifest>);
static_assert(cbor::adapters::wire_destination<std::map<std::vector<std::byte>, int>>);
static_assert(!cbor::adapters::wire_source<std::multimap<std::string, int>>);
static_assert(!cbor::adapters::wire_source<std::map<double, int>>);
static_assert(!cbor::adapters::wire_source<char>);

namespace {

template <class T>
std::vector<std::uint8_t> encode(T const& value, cbor::encoding_profile profile) {
    error_code ec;
    auto bytes = wire_test::encode(value, profile, ec);
    BOOST_TEST(!ec);
    return bytes;
}

template <class T>
T decode(std::vector<std::uint8_t> const& bytes, error_code& ec, wire::project_options opt = {}) {
    T out{};
    auto document = cbor::views::read(cbor::bytes_view(bytes));
    if (!document) {
        ec = document.error().code;
        return out;
    }
    cbor::adapters::project(document->root(), out, ec, opt);
    return out;
}

void record_orders() {
    model::file_entry const entry{.name = "demo", .size = 42};
    auto const expected = hex("a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a");
    BOOST_TEST(encode(entry, cbor::encoding_profile::rfc8949_core_deterministic) == expected);
    BOOST_TEST(encode(entry, cbor::encoding_profile::rfc8949_length_first) == expected);
    BOOST_TEST(encode(entry, cbor::encoding_profile::general) == expected);
    error_code ec;
    BOOST_TEST(decode<model::file_entry>(expected, ec) == entry);
    BOOST_TEST(!ec);
}

void manifest_bytes() {
    auto const value = wire_test::sample_manifest();
    auto const deterministic = hex(wire_test::manifest_deterministic);
    BOOST_TEST(encode(value, cbor::encoding_profile::rfc8949_core_deterministic) == deterministic);
    BOOST_TEST(encode(value, cbor::encoding_profile::rfc8949_length_first) == deterministic);
    BOOST_TEST(encode(value, cbor::encoding_profile::general) == hex(wire_test::manifest_general));
    error_code ec;
    BOOST_TEST(decode<model::manifest>(deterministic, ec) == value);
    BOOST_TEST(!ec);
}

void mixed_integer_keys() {
    // 24 encodes as 18 18 and -1 as 20: core deterministic puts 24 first,
    // length-first puts -1 first.
    std::map<std::int64_t, int> const keys{{24, 1}, {-1, 2}};
    BOOST_TEST(encode(keys, cbor::encoding_profile::rfc8949_core_deterministic) ==
               hex("a2 18 18 01 20 02"));
    BOOST_TEST(encode(keys, cbor::encoding_profile::rfc8949_length_first) ==
               hex("a2 20 02 18 18 01"));
    error_code ec;
    BOOST_TEST((decode<std::map<std::int64_t, int>>(hex("a2 20 02 18 18 01"), ec) == keys));
    BOOST_TEST(!ec);
}

void byte_string_keys() {
    std::map<std::vector<std::byte>, int> const keys{
        {{std::byte{2}}, 1},
        {{std::byte{1}, std::byte{0}}, 2},
    };
    // h'02' (41 02) precedes h'0100' (42 01 00) under both orders.
    auto const expected = hex("a2 41 02 01 42 01 00 02");
    BOOST_TEST(encode(keys, cbor::encoding_profile::rfc8949_core_deterministic) == expected);
    BOOST_TEST(encode(keys, cbor::encoding_profile::rfc8949_length_first) == expected);
    error_code ec;
    BOOST_TEST((decode<std::map<std::vector<std::byte>, int>>(expected, ec) == keys));
    BOOST_TEST(!ec);
    // A text key never fills a byte string key.
    decode<std::map<std::vector<std::byte>, int>>(hex("a1 61 61 01"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
}

void unordered_iteration_independence() {
    std::unordered_map<std::string, int> a;
    std::unordered_map<std::string, int> b;
    for (int i = 0; i < 64; ++i) {
        a.emplace("k" + std::to_string(i), i);
    }
    for (int i = 63; i >= 0; --i) {
        b.emplace("k" + std::to_string(i), i);
    }
    BOOST_TEST(encode(a, cbor::encoding_profile::rfc8949_core_deterministic) ==
               encode(b, cbor::encoding_profile::rfc8949_core_deterministic));
}

void round_trip_leaves() {
    local::sample const value{
        .small = -128,
        .ratio = -0.0,
        .flag = true,
        .blob = {std::byte{0}, std::byte{0xff}},
        .numbers = {-1, 0, 1},
        .by_id = {{-5, "x"}, {7, "y"}},
    };
    for (auto const profile :
         {cbor::encoding_profile::general, cbor::encoding_profile::rfc8949_core_deterministic}) {
        auto const bytes = encode(value, profile);
        error_code ec;
        auto const back = decode<local::sample>(bytes, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(back == value);
        BOOST_TEST(std::signbit(back.ratio));
    }
}

void precedence() {
    // The CBOR override wins over the shared name.
    BOOST_TEST(encode(local::renamed{1}, cbor::encoding_profile::general) ==
               hex("a1 64 63 62 6f 72 01"));
}

void integer_key_is_not_text() {
    // {1: "demo", "length": 42} must not match the "name" field, even when
    // unknown keys are ignored: the key kind is checked before its name.
    error_code ec;
    auto const input = hex("a2 01 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a");
    decode<model::file_entry>(input, ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    decode<model::file_entry>(input, ec, {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(ec == cbor::errc::type_mismatch);
}

void chunked_record_keys() {
    // "name" as an indefinite text key in two chunks, "length" definite.
    auto const input = hex("a2 7f 62 6e 61 62 6d 65 ff 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a");
    error_code ec;
    BOOST_TEST(decode<model::file_entry>(input, ec) == (model::file_entry{"demo", 42}));
    BOOST_TEST(!ec);
}

void malformed_record_keys() {
    // A text key with invalid UTF-8 is invalid_utf8 under both policies, for
    // every destination, as in typed parsing: never a type mismatch of the
    // destination. "\xff" definite, then "n" "\xff" as an indefinite key.
    auto const definite = hex("a2 61 ff 61 61 66 6c 65 6e 67 74 68 01");
    auto const chunked = hex("a2 7f 61 6e 61 ff ff 61 61 66 6c 65 6e 67 74 68 01");
    for (auto const& input : {definite, chunked}) {
        for (auto const policy : {wire::unknown_keys::reject, wire::unknown_keys::ignore}) {
            error_code ec;
            decode<model::file_entry>(input, ec, {.unknown = policy});
            BOOST_TEST(ec == cbor::errc::invalid_utf8);
            decode<local::empty_record>(input, ec, {.unknown = policy});
            BOOST_TEST(ec == cbor::errc::invalid_utf8);
        }
        error_code ec;
        decode<std::map<std::string, int>>(input, ec);
        BOOST_TEST(ec == cbor::errc::invalid_utf8);
        decode<std::map<std::int64_t, int>>(input, ec);
        BOOST_TEST(ec == cbor::errc::invalid_utf8);
    }
    // The key of a later entry is checked when the traversal reaches it,
    // after the earlier fields converted.
    error_code ec;
    decode<model::file_entry>(hex("a2 64 6e 61 6d 65 61 61 62 6c ff 01"), ec);
    BOOST_TEST(ec == cbor::errc::invalid_utf8);
    // A tagged key is refused for its tag first.
    decode<model::file_entry>(hex("a1 c0 61 ff 01"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
}

void unsized_sequences() {
    // A range without a size writes an indefinite array, which the
    // deterministic profiles refuse; reading it back is exact.
    std::forward_list<int> const values{1, 2};
    BOOST_TEST(encode(values, cbor::encoding_profile::general) == hex("9f 01 02 ff"));
    for (auto const profile : {
             cbor::encoding_profile::rfc8949_core_deterministic,
             cbor::encoding_profile::rfc8949_length_first,
         }) {
        error_code ec;
        BOOST_TEST(wire_test::encode(values, profile, ec).empty());
        BOOST_TEST(ec == cbor::errc::non_deterministic_encoding);
    }
    error_code ec;
    BOOST_TEST((decode<std::vector<int>>(hex("9f 01 02 ff"), ec) == std::vector<int>{1, 2}));
    BOOST_TEST(!ec);
}

void closed_records() {
    error_code ec;
    // Missing "length".
    decode<model::file_entry>(hex("a1 64 6e 61 6d 65 64 64 65 6d 6f"), ec);
    BOOST_TEST(ec == wire::errc::missing_field);
    // Duplicate "name".
    decode<model::file_entry>(
        hex("a3 64 6e 61 6d 65 61 61 64 6e 61 6d 65 61 62 66 6c 65 6e 67 74 68 01"), ec);
    BOOST_TEST(ec == cbor::errc::duplicate_key);
    // Unknown "x".
    auto const unknown = hex("a3 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 01 61 78 01");
    decode<model::file_entry>(unknown, ec);
    BOOST_TEST(ec == wire::errc::unknown_field);
    BOOST_TEST(decode<model::file_entry>(unknown, ec, {.unknown = wire::unknown_keys::ignore}) ==
               (model::file_entry{"a", 1}));
    BOOST_TEST(!ec);
    // Out of range for an unsigned target.
    decode<model::file_entry>(hex("a2 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 20"), ec);
    BOOST_TEST(ec == cbor::errc::number_out_of_range);
    // A lazily discovered malformed descendant: truncated text.
    decode<model::file_entry>(hex("a2 64 6e 61 6d 65 65 64 65"), ec);
    BOOST_TEST(ec == cbor::errc::unexpected_eof);
}

void text_versus_bytes() {
    // A byte string never initializes std::string, and text never a byte vector.
    error_code ec;
    decode<model::file_entry>(hex("a2 64 6e 61 6d 65 41 61 66 6c 65 6e 67 74 68 01"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    decode<std::vector<std::byte>>(hex("61 61"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    // Invalid UTF-8 is refused on output and on input.
    (void)wire_test::encode(model::file_entry{.name = "\xff", .size = 1},
                            cbor::encoding_profile::general, ec);
    BOOST_TEST(ec == cbor::errc::invalid_utf8);
    decode<std::string>(hex("61 ff"), ec);
    BOOST_TEST(ec == cbor::errc::invalid_utf8);
}

void tags_are_refused() {
    // Tags carry meaning the application types cannot hold: every input path
    // refuses a tagged item instead of dropping its tag.
    error_code ec;
    decode<std::uint64_t>(hex("c1 1a 51 4b 67 b0"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    decode<std::vector<std::byte>>(hex("c2 41 01"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    decode<std::vector<int>>(hex("d8 20 80"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    // A tagged record key is not a record key.
    decode<local::text_only>(hex("a1 c0 64 74 65 78 74 60"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
}

void float_widths() {
    error_code ec;
    // binary16 1.5, binary64 -0.0 into float and double.
    auto const value = decode<local::floats>(
        hex("a2 66 6e 61 72 72 6f 77 f9 3e 00 64 77 69 64 65 fb 80 00 00 00 00 00 00 00"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(value.narrow == 1.5F);
    BOOST_TEST(std::signbit(value.wide));
    // A binary32 signaling NaN keeps its exact payload in a float.
    auto const nan = decode<float>(hex("fa 7f 80 00 01"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(nan), 0x7f800001U);
    // A binary16 NaN payload widens exactly into a double.
    auto const wide_nan = decode<double>(hex("f9 7c 01"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(wide_nan), 0x7ff0040000000000ULL);
    // binary64 0.1 does not fit a float exactly.
    decode<float>(hex("fb 3f b9 99 99 99 99 99 9a"), ec);
    BOOST_TEST(ec == cbor::errc::unsupported_representation);
    // An integer never initializes a float.
    decode<double>(hex("01"), ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    // Width is preserved on output in the general profile.
    BOOST_TEST(encode(1.5F, cbor::encoding_profile::general) == hex("fa 3f c0 00 00"));
    BOOST_TEST(encode(1.5F, cbor::encoding_profile::rfc8949_core_deterministic) == hex("f9 3e 00"));
}

void lazy_error_timing() {
    // views::read accepts the root; the projection discovers the truncated
    // third element only when it reaches it, after the first two elements
    // were committed to the sequence destination.
    auto const input = hex("83 01 02 19 01");
    auto document = cbor::views::read(cbor::bytes_view(input));
    BOOST_TEST(document.has_value());
    std::vector<int> numbers;
    error_code ec;
    cbor::adapters::project(document->root(), numbers, ec);
    BOOST_TEST(ec == cbor::errc::unexpected_eof);
    BOOST_TEST((numbers == std::vector<int>{1, 2}));
    // A record root is staged: a failure leaves the destination untouched.
    model::file_entry entry{.name = "keep", .size = 7};
    auto const truncated = hex("a2 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 19 01");
    auto record = cbor::views::read(cbor::bytes_view(truncated));
    BOOST_TEST(record.has_value());
    cbor::adapters::project(record->root(), entry, ec);
    BOOST_TEST(ec == cbor::errc::unexpected_eof);
    BOOST_TEST(entry == (model::file_entry{"keep", 7}));
    // An ignored entry is skipped structurally: its invalid UTF-8 is never read.
    auto const ignored = hex("a3 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 01 61 78 61 ff");
    BOOST_TEST(decode<model::file_entry>(ignored, ec, {.unknown = wire::unknown_keys::ignore}) ==
               (model::file_entry{"a", 1}));
    BOOST_TEST(!ec);
    // A structurally malformed ignored entry is still found by the traversal.
    auto const broken = hex("a3 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 01 61 78 5f 61");
    decode<model::file_entry>(broken, ec, {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(ec == cbor::errc::invalid_string_chunk);
}

void failed_accessor_does_not_poison() {
    auto const input = hex("a2 61 61 01 61 62 63 74 77 6f");
    auto document = cbor::views::read(cbor::bytes_view(input));
    BOOST_TEST(document.has_value());
    auto const root = document->root();
    // A failed accessor and a failed projection.
    BOOST_TEST(!root.as_integer());
    std::map<std::string, int> wrong;
    error_code ec;
    cbor::adapters::project(root, wrong, ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    // The same view still iterates and projects.
    auto map = root.as_map();
    BOOST_TEST(map.has_value());
    std::size_t entries = 0;
    for (auto const entry : *map) {
        BOOST_TEST(entry.has_value());
        ++entries;
    }
    BOOST_TEST_EQ(entries, 2U);
    std::map<std::string, std::string> texts;
    cbor::adapters::project(root, texts, ec);
    BOOST_TEST(ec == cbor::errc::type_mismatch);
    auto map_view = root.as_map();
    BOOST_TEST(map_view.has_value());
    auto const first = map_view->begin();
    BOOST_TEST((*first).has_value());
    int one = 0;
    cbor::adapters::project((*first)->value, one, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(one, 1);
}

void preserved_keys_and_duplicates() {
    // Keys of every kind and a duplicate integer key stay visible in wire
    // order through the native views.
    // {1: 0, -2: 0, h'00': 0, "a": 0, [1]: 0, {}: 0, 1.5: 0, 0(""): 0, true: 0, null: 0, 1: 1}
    auto const input =
        hex("ab 01 00 21 00 41 00 00 61 61 00 81 01 00 a0 00 f9 3e 00 00"
            " c0 60 00 f5 00 f6 00 01 01");
    auto document = cbor::views::read(cbor::bytes_view(input));
    BOOST_TEST(document.has_value());
    auto map = document->root().as_map();
    BOOST_TEST(map.has_value());
    using kind = decltype(document->root().type());
    std::vector<kind> kinds;
    std::size_t tagged = 0;
    for (auto entry : *map) {
        BOOST_TEST(entry.has_value());
        kinds.push_back(entry->key.type());
        auto const tags = entry->key.tags();
        tagged += tags.begin() == tags.end() ? 0 : 1;
    }
    std::vector<kind> const expected{
        kind::unsigned_integer,
        kind::negative_integer,
        kind::byte_string,
        kind::text_string,
        kind::array,
        kind::map,
        kind::floating_point,
        kind::text_string,
        kind::boolean,
        kind::null,
        kind::unsigned_integer,
    };
    BOOST_TEST(kinds == expected);
    BOOST_TEST_EQ(tagged, 1U);
    // The duplicate is preserved by the view and refused by a unique map.
    auto const duplicates = hex("a2 01 61 61 01 61 62");
    error_code ec;
    auto const by_id = decode<std::map<std::int64_t, std::string>>(duplicates, ec);
    BOOST_TEST(ec == wire::errc::sink_rejected);
    BOOST_TEST_EQ(by_id.size(), 1U);
}

void destination_containers() {
    // A Boost.Container vector of records and a Boost.MultiIndex sequence
    // whose unique index refuses a duplicate name.
    auto const ok =
        hex("a2 67 65 6e 74 72 69 65 73 81 a2 64 6e 61 6d 65 61 61 66 6c 65 6e 67"
            " 74 68 01 65 6e 61 6d 65 73 82 61 61 61 62");
    error_code ec;
    auto const value = decode<local::catalog>(ok, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(value.entries.size(), 1U);
    BOOST_TEST_EQ(value.names.size(), 2U);
    auto const duplicate = hex("a2 67 65 6e 74 72 69 65 73 80 65 6e 61 6d 65 73 82 61 61 61 61");
    decode<local::catalog>(duplicate, ec);
    BOOST_TEST(ec == wire::errc::sink_rejected);
    // Writing uses the same schema.
    local::catalog source;
    source.entries.push_back({.name = "a", .size = 1});
    source.names.push_back("a");
    source.names.push_back("b");
    BOOST_TEST(encode(source, cbor::encoding_profile::general) == ok);
}

void integer_ranges() {
    error_code ec;
    BOOST_TEST_EQ(decode<std::int64_t>(hex("3b 7f ff ff ff ff ff ff ff"), ec),
                  (std::numeric_limits<std::int64_t>::min)());
    BOOST_TEST(!ec);
    decode<std::int64_t>(hex("3b 80 00 00 00 00 00 00 00"), ec);
    BOOST_TEST(ec == cbor::errc::number_out_of_range);
    BOOST_TEST_EQ(decode<std::uint64_t>(hex("1b ff ff ff ff ff ff ff ff"), ec),
                  (std::numeric_limits<std::uint64_t>::max)());
    BOOST_TEST(!ec);
    decode<std::int8_t>(hex("18 80"), ec);
    BOOST_TEST(ec == cbor::errc::number_out_of_range);
    BOOST_TEST(encode(std::int64_t{-1}, cbor::encoding_profile::general) == hex("20"));
    BOOST_TEST(encode((std::numeric_limits<std::int64_t>::min)(),
                      cbor::encoding_profile::general) == hex("3b 7f ff ff ff ff ff ff ff"));
}

}  // namespace

int main() {
    record_orders();
    manifest_bytes();
    mixed_integer_keys();
    byte_string_keys();
    unordered_iteration_independence();
    round_trip_leaves();
    precedence();
    integer_key_is_not_text();
    chunked_record_keys();
    malformed_record_keys();
    unsized_sequences();
    closed_records();
    text_versus_bytes();
    tags_are_refused();
    float_widths();
    lazy_error_timing();
    failed_accessor_does_not_poison();
    preserved_keys_and_duplicates();
    destination_containers();
    integer_ranges();
    return boost::report_errors();
}
