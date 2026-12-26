// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The Wire binding of MessagePack: the shared file_entry and manifest
// through decode_into, parse_view with project, encode and the generic
// cursor pump; exact bytes; closed records; integer ranges; text versus
// bytes and UTF-8; float widths and bits; timestamps; integer keys; the
// deterministic profile; Boost.Container and Boost.MultiIndex destinations;
// incremental typed parsing at every split.

#include <webcpp/data_formats/message_pack/codecs.hpp>
#include "../support/result.hpp"

#include "support/bookkeeping.hpp"
#include "support/common.hpp"
#include "support/model.hpp"

#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <boost/multi_index/hashed_index.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <forward_list>
#include <limits>
#include <list>
#include <map>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace test;
namespace wire = webcpp::wire;
namespace adapters = mp::adapters;
using model::file_entry;
using model::manifest;

struct numbers {
    std::uint8_t small{};
    std::int64_t wide{};
    bool operator==(numbers const&) const = default;
};
BOOST_DESCRIBE_STRUCT(numbers, (), (small, wide))

struct blobs {
    std::string text;
    std::vector<std::byte> data;
    bool operator==(blobs const&) const = default;
};
BOOST_DESCRIBE_STRUCT(blobs, (), (text, data))

struct floats {
    float narrow{};
    double wide{};
};
BOOST_DESCRIBE_STRUCT(floats, (), (narrow, wide))

struct stamped {
    mp::timestamp at;
    bool operator==(stamped const&) const = default;
};
BOOST_DESCRIBE_STRUCT(stamped, (), (at))

struct empty_record {
    bool operator==(empty_record const&) const = default;
};
BOOST_DESCRIBE_STRUCT(empty_record, (), ())

struct defaults {
    std::string label = "preset";
    bool operator==(defaults const&) const = default;
};
BOOST_DESCRIBE_STRUCT(defaults, (), (label))

struct collection_defaults {
    std::vector<int> xs{9};
    std::map<std::string, int> tags{{"old", 7}};
    bool operator==(collection_defaults const&) const = default;
};
BOOST_DESCRIBE_STRUCT(collection_defaults, (), (xs, tags))

struct renamed {
    std::int32_t value{};
    bool operator==(renamed const&) const = default;
};
BOOST_DESCRIBE_STRUCT(renamed, (), (value))

struct latin1_key {
    std::int32_t value{};
    bool operator==(latin1_key const&) const = default;
};
BOOST_DESCRIBE_STRUCT(latin1_key, (), (value))

// Insertion does not require knowing the size of the target in advance.
struct unsized_list : std::list<int> {
    [[nodiscard]] std::size_t size() const = delete;
};

struct unsized_member {
    std::forward_list<int> values;
};
BOOST_DESCRIBE_STRUCT(unsized_member, (), (values))

// Forty strings: an element much larger than the one byte its encoding needs.
struct wide_record {
    std::string a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, c0,
        c1, c2, c3, c4, c5, c6, c7, c8, c9, d0, d1, d2, d3, d4, d5, d6, d7, d8, d9;
};
BOOST_DESCRIBE_STRUCT(wide_record, (),
                      (a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, b0, b1, b2, b3, b4, b5, b6, b7, b8,
                       b9, c0, c1, c2, c3, c4, c5, c6, c7, c8, c9, d0, d1, d2, d3, d4, d5, d6, d7,
                       d8, d9))

/** A resource that remembers the largest request it served, a standard container's own
    bookkeeping (support/bookkeeping.hpp) left out. */
class largest_request final : public std::pmr::memory_resource {
    std::size_t largest_{};

    void* do_allocate(std::size_t n, std::size_t align) override {
        if (!is_bookkeeping(n, align)) {
            largest_ = (std::max)(largest_, n);
        }
        return std::pmr::new_delete_resource()->allocate(n, align);
    }

    void do_deallocate(void* p, std::size_t n, std::size_t align) override {
        std::pmr::new_delete_resource()->deallocate(p, n, align);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& other) const noexcept override {
        return this == &other;
    }

public:
    [[nodiscard]] std::size_t largest() const noexcept { return largest_; }
};

}  // namespace

// The MessagePack override wins over the shared Wire name.
template <>
inline constexpr std::string_view webcpp::wire::field_name<&renamed::value> = "shared";
template <>
inline constexpr std::string_view
    webcpp::data_formats::message_pack::adapters::field_name<&renamed::value> = "v";
// A Latin-1 name: valid only under the opaque text policy.
template <>
inline constexpr std::string_view
    webcpp::data_formats::message_pack::adapters::field_name<&latin1_key::value> = "\xe9t\xe9";

namespace {

namespace mi = boost::multi_index;
using unique_files = mi::multi_index_container<
    file_entry,
    mi::indexed_by<mi::sequenced<>,
                   mi::hashed_unique<mi::member<file_entry, std::string, &file_entry::name>>>>;

static_assert(adapters::wire_source<file_entry> && adapters::wire_destination<file_entry>);
static_assert(adapters::wire_source<manifest> && adapters::wire_destination<manifest>);
static_assert(adapters::wire_destination<boost::container::vector<file_entry>>);
static_assert(adapters::wire_destination<unique_files>);
static_assert(adapters::wire_destination<std::map<std::int32_t, std::string>>);
// MessagePack declares counts up front: unsized ranges are excluded at any depth.
static_assert(!adapters::wire_source<std::forward_list<int>>);
static_assert(!adapters::wire_destination<std::forward_list<int>>);
static_assert(!adapters::wire_source<unsized_member>);
static_assert(!adapters::wire_source<unsized_list>);
static_assert(adapters::wire_destination<unsized_list>);
static_assert(!webcpp::codecs::encodable<unsized_list, mp::formats::message_pack_t>);
static_assert(webcpp::codecs::decodable<unsized_list, mp::formats::message_pack_t>);
static_assert(!adapters::wire_source<std::vector<std::forward_list<int>>>);
static_assert(!adapters::wire_source<std::map<std::string, std::forward_list<int>>>);
static_assert(adapters::wire_source<std::list<int>> && adapters::wire_destination<std::list<int>>);
// Record names must be UTF-8 unless the text policy is opaque.
static_assert(!adapters::wire_source<latin1_key> && !adapters::wire_destination<latin1_key>);
static_assert(!adapters::wire_source<std::vector<latin1_key>>);
static_assert(adapters::wire_source<latin1_key, mp::text_policy::opaque>);
static_assert(adapters::wire_destination<latin1_key, mp::text_policy::opaque>);
static_assert(!adapters::wire_destination<std::map<std::string, latin1_key>>);
static_assert(!webcpp::codecs::encodable<latin1_key, mp::formats::message_pack_t>);

template <class T, mp::text_policy Text = mp::text_policy::utf8>
concept resettable =
    requires(mp::basic_serializer<Text>& writer, T const* source) { writer.reset(source); };
static_assert(resettable<manifest>);
static_assert(!resettable<unsized_member>);
static_assert(!resettable<std::vector<latin1_key>>);
static_assert(resettable<std::vector<latin1_key>, mp::text_policy::opaque>);
static_assert(!resettable<unsized_member, mp::text_policy::opaque>);
static_assert(!adapters::wire_source<char>);
static_assert(!adapters::wire_source<std::map<double, int>>);
static_assert(!adapters::wire_source<std::multimap<std::string, int>>);
static_assert(!adapters::wire_source<long double>);

bytes encode(auto const& value, mp::encode_options const& options = {}) {
    error_code ec;
    auto out = test_support::take(
        webcpp::codecs::encode(mp::formats::message_pack_t{.writing = options}, value), ec);
    BOOST_TEST(!ec);
    return out;
}

template <class T>
T parsed(bytes const& input, error_code& ec, wire::project_options mapping = {}) {
    T out{};
    ec = webcpp::codecs::decode_into(mp::formats::message_pack_t{.mapping = mapping},
                                     mp::byte_view(input), out)
             .error();
    return out;
}

template <class T>
T projected(bytes const& input, error_code& ec, wire::project_options mapping = {}) {
    T out{};
    auto doc = mp::parse_view(input);
    if (!doc) {
        ec = doc.error().code;
        return out;
    }
    adapters::project(doc->root(), out, ec, mapping);
    return out;
}

/** The same failure from direct parsing and from projection. */
template <class T>
void both_fail(bytes const& input, mp::errc expected, wire::project_options mapping = {}) {
    error_code ec;
    (void)parsed<T>(input, ec, mapping);
    BOOST_TEST(ec == expected);
    error_code pec;
    (void)projected<T>(input, pec, mapping);
    BOOST_TEST(pec == expected);
}

void shared_fixtures() {
    auto const entry_bytes = hex(model::file_entry_hex);
    BOOST_TEST_EQ(hex_of(encode(model::demo_entry)), hex_of(entry_bytes));
    error_code ec;
    BOOST_TEST(parsed<file_entry>(entry_bytes, ec) == model::demo_entry);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(entry_bytes, ec) == model::demo_entry);
    BOOST_TEST(!ec);

    auto const manifest_bytes = hex(model::manifest_hex);
    BOOST_TEST_EQ(hex_of(encode(model::demo_manifest)), hex_of(manifest_bytes));
    BOOST_TEST(parsed<manifest>(manifest_bytes, ec) == model::demo_manifest);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<manifest>(manifest_bytes, ec) == model::demo_manifest);
    BOOST_TEST(!ec);

    // The generic pump: the cursor drives the typed reader.
    mp::cursor c(manifest_bytes);
    manifest pumped{};
    adapters::typed_reader<manifest> reader(pumped);
    BOOST_TEST(wire::drive(c, reader, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec);
    BOOST_TEST(c.done());
    BOOST_TEST(reader.done());
    BOOST_TEST(pumped == model::demo_manifest);

    // The {"a":42} fixture through a dynamic map.
    auto const a = hex("81 a1 61 2a");
    auto const m = parsed<std::map<std::string, std::uint8_t>>(a, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(m == (std::map<std::string, std::uint8_t>{{"a", 42}}));
    BOOST_TEST_EQ(hex_of(encode(m)), "81a1612a");

    // Format override, then the shared name.
    BOOST_TEST_EQ(hex_of(encode(renamed{7})), "81a17607");
    BOOST_TEST(parsed<renamed>(hex("81 a1 76 07"), ec) == renamed{7});
    BOOST_TEST(!ec);

    // An empty record is an empty map.
    BOOST_TEST_EQ(hex_of(encode(empty_record{})), "80");
    (void)parsed<empty_record>(hex("80"), ec);
    BOOST_TEST(!ec);
    both_fail<empty_record>(hex("81 a1 61 c0"), mp::errc::unknown_field);

    // Non-minimal widths decode to the same record.
    auto const wide =
        hex("de 00 02 d9 04 6e 61 6d 65 db 00 00 00 04 64 65 6d 6f da 00 06 6c 65 6e 67 74 "
            "68 d3 00 00 00 00 00 00 00 2a");
    BOOST_TEST(parsed<file_entry>(wide, ec) == model::demo_entry);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(wide, ec) == model::demo_entry);
    BOOST_TEST(!ec);

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
    file_entry thrown{};
    webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(entry_bytes), thrown)
        .value();
    BOOST_TEST(thrown == model::demo_entry);
    BOOST_TEST_EQ(
        hex_of(test_support::octets(
            webcpp::codecs::encode(mp::formats::message_pack, model::demo_entry).value())),
        hex_of(entry_bytes));
    auto const doc = mp::parse_view(entry_bytes);
    file_entry from_view{};
    adapters::project(doc->root(), from_view);
    BOOST_TEST(from_view == model::demo_entry);
    bool raised = false;
    try {
        file_entry bad{};
        webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(hex("81 a1 78 c0")),
                                    bad)
            .value();
    } catch (boost::system::system_error const& e) {
        raised = e.code() == mp::errc::unknown_field;
    }
    BOOST_TEST(raised);
    raised = false;
    try {
        file_entry bad{};
        auto const empty = hex("80");
        auto const d = mp::parse_view(empty);
        adapters::project(d->root(), bad);
    } catch (boost::system::system_error const& e) {
        raised = e.code() == mp::errc::missing_field;
    }
    BOOST_TEST(raised);
    raised = false;
    try {
        (void)test_support::octets(
            webcpp::codecs::encode(mp::formats::message_pack, blobs{.text = "\xff", .data = {}})
                .value());
    } catch (boost::system::system_error const& e) {
        raised = e.code() == mp::errc::invalid_utf8;
    }
    BOOST_TEST(raised);
#endif
}

void closed_records() {
    // An unknown key, in parsing and in projection.
    auto const extra =
        hex("83 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a a5 6f 77 6e 65 72 92 01 81 "
            "a1 78 c0");
    both_fail<file_entry>(extra, mp::errc::unknown_field);
    error_code ec;
    wire::project_options const ignore{wire::unknown_keys::ignore};
    BOOST_TEST(parsed<file_entry>(extra, ec, ignore) == model::demo_entry);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(extra, ec, ignore) == model::demo_entry);
    BOOST_TEST(!ec);

    // A missing field and a repeated one.
    both_fail<file_entry>(hex("81 a4 6e 61 6d 65 a4 64 65 6d 6f"), mp::errc::missing_field);
    both_fail<file_entry>(hex("83 a4 6e 61 6d 65 a0 a4 6e 61 6d 65 a0 a6 6c 65 6e 67 74 68 00"),
                          mp::errc::duplicate_key);

    // A key that is not a str never names a field.
    both_fail<file_entry>(hex("81 01 c0"), mp::errc::type_mismatch);
    both_fail<file_entry>(hex("81 c4 04 6e 61 6d 65 a0"), mp::errc::type_mismatch);

    // Validate names even when ignoring unknown values. Skip the value itself.
    both_fail<file_entry>(hex("81 a1 ff c0"), mp::errc::invalid_utf8);
    both_fail<file_entry>(hex("81 a8 61 62 63 64 65 66 67 e2 c0"), mp::errc::invalid_utf8, ignore);
    auto const odd = hex("83 a4 6e 61 6d 65 a0 a6 6c 65 6e 67 74 68 00 a1 78 a1 ff");
    BOOST_TEST(parsed<file_entry>(odd, ec, ignore) == (file_entry{"", 0}));
    BOOST_TEST(!ec);
    BOOST_TEST(projected<file_entry>(odd, ec, ignore) == (file_entry{"", 0}));
    BOOST_TEST(!ec);

    // A record where another kind is.
    both_fail<file_entry>(hex("90"), mp::errc::type_mismatch);
    both_fail<manifest>(hex("82 a5 66 69 6c 65 73 80 a4 74 61 67 73 80"), mp::errc::type_mismatch);
}

void integers() {
    error_code ec;
    auto const ok = hex("82 a5 73 6d 61 6c 6c cc ff a4 77 69 64 65 d3 80 00 00 00 00 00 00 00");
    BOOST_TEST(parsed<numbers>(ok, ec) == (numbers{255, std::numeric_limits<std::int64_t>::min()}));
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(hex_of(encode(numbers{255, std::numeric_limits<std::int64_t>::min()})),
                  hex_of(ok));
    both_fail<numbers>(hex("82 a5 73 6d 61 6c 6c cd 01 00 a4 77 69 64 65 00"),
                       mp::errc::integer_overflow);
    both_fail<numbers>(hex("82 a5 73 6d 61 6c 6c ff a4 77 69 64 65 00"),
                       mp::errc::integer_overflow);
    both_fail<numbers>(hex("82 a5 73 6d 61 6c 6c 00 a4 77 69 64 65 cf 80 00 00 00 00 00 00 00"),
                       mp::errc::integer_overflow);
    // No guessing between kinds.
    both_fail<numbers>(hex("82 a5 73 6d 61 6c 6c ca 00 00 00 00 a4 77 69 64 65 00"),
                       mp::errc::type_mismatch);
    both_fail<numbers>(hex("82 a5 73 6d 61 6c 6c c3 a4 77 69 64 65 00"), mp::errc::type_mismatch);
    both_fail<floats>(hex("82 a6 6e 61 72 72 6f 77 01 a4 77 69 64 65 01"), mp::errc::type_mismatch);

    // The full unsigned range, and a root integer.
    auto const top = parsed<std::uint64_t>(hex("cf ff ff ff ff ff ff ff ff"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(top == std::numeric_limits<std::uint64_t>::max());
    BOOST_TEST_EQ(hex_of(encode(top)), "cfffffffffffffffff");
    BOOST_TEST_EQ(hex_of(encode(std::int16_t{-33})), "d0df");
    BOOST_TEST_EQ(hex_of(encode(std::int64_t{5})), "05");
}

void text_and_bytes() {
    error_code ec;
    blobs const value{.text = "h\xc3\xa9", .data = {std::byte{0}, std::byte{0xff}}};
    auto const wire_bytes = hex("82 a4 74 65 78 74 a3 68 c3 a9 a4 64 61 74 61 c4 02 00 ff");
    BOOST_TEST_EQ(hex_of(encode(value)), hex_of(wire_bytes));
    BOOST_TEST(parsed<blobs>(wire_bytes, ec) == value);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<blobs>(wire_bytes, ec) == value);
    BOOST_TEST(!ec);

    // str and bin are distinct families.
    both_fail<blobs>(hex("82 a4 74 65 78 74 c4 00 a4 64 61 74 61 c4 00"), mp::errc::type_mismatch);
    both_fail<blobs>(hex("82 a4 74 65 78 74 a0 a4 64 61 74 61 a0"), mp::errc::type_mismatch);

    // Invalid UTF-8: rejected by default, accepted under the opaque opt-in.
    auto const raw = hex("82 a4 74 65 78 74 a2 c3 28 a4 64 61 74 61 c4 00");
    both_fail<blobs>(raw, mp::errc::invalid_utf8);
    both_fail<std::map<std::string, int>>(hex("81 a1 80 00"), mp::errc::invalid_utf8);
    blobs opaque{};
    ec = webcpp::codecs::decode_into(mp::formats::basic_message_pack_t<mp::text_policy::opaque>(),
                                     mp::byte_view(raw), opaque)
             .error();
    BOOST_TEST(!ec);
    BOOST_TEST(opaque.text == "\xc3\x28");
    auto doc = mp::parse_view(raw);
    blobs opaque_view{};
    adapters::project<mp::text_policy::opaque>(doc->root(), opaque_view, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(opaque_view == opaque);

    // Writing checks too; the opaque policy writes the bytes unchanged.
    auto const refused = webcpp::codecs::encode(mp::formats::message_pack, opaque);
    BOOST_TEST(!refused && refused.error() == mp::errc::invalid_utf8);
    auto const written = test_support::take(
        webcpp::codecs::encode(mp::formats::basic_message_pack_t<mp::text_policy::opaque>(),
                               opaque),
        ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(hex_of(written), hex_of(raw));

    // Embedded zeroes are text, and a root string works the same.
    auto const zero = parsed<std::string>(hex("a3 61 00 62"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(zero == std::string("a\0b", 3));
    BOOST_TEST_EQ(hex_of(encode(zero)), "a3610062");
}

void float_widths() {
    error_code ec;
    // float keeps binary32, double keeps binary64, NaN payloads and signed zeroes included.
    floats const value{.narrow = std::bit_cast<float>(0x7f800001u), .wide = -0.0};
    auto const out = encode(value);
    BOOST_TEST_EQ(hex_of(out), "82a66e6172726f77ca7f800001a477696465cb8000000000000000");
    auto const back = parsed<floats>(out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(back.narrow), 0x7f800001u);
    BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(back.wide), 0x8000000000000000ULL);
    auto const viewed = projected<floats>(out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(viewed.narrow), 0x7f800001u);

    // binary32 widens into double bit for bit, a signaling NaN included.
    auto const widened = parsed<double>(hex("ca 7f 80 00 01"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(widened), 0x7ff0000020000000ULL);
    auto const sub = parsed<double>(hex("ca 00 00 00 01"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(sub), 0x36a0000000000000ULL);

    // binary64 narrows into float only when exact.
    BOOST_TEST_EQ(parsed<float>(hex("cb 3f f8 00 00 00 00 00 00"), ec), 1.5f);
    BOOST_TEST(!ec);
    both_fail<float>(hex("cb 3f b9 99 99 99 99 99 9a"), mp::errc::unsupported_value);
    both_fail<float>(hex("cb 7e 37 e4 3c 88 00 75 9c"), mp::errc::unsupported_value);
    both_fail<float>(hex("cb 7f f0 00 00 00 00 00 01"), mp::errc::unsupported_value);
    auto const nan32 = parsed<float>(hex("cb ff f8 00 00 20 00 00 00"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(nan32), 0xffc00001u);
}

void timestamps() {
    error_code ec;
    stamped const value{{.seconds = 1514862245, .nanoseconds = 678901234}};
    auto const out = encode(value);
    BOOST_TEST_EQ(hex_of(out), "81a26174d7ffa1dcd7c85a4af6a5");
    BOOST_TEST(parsed<stamped>(out, ec) == value);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<stamped>(out, ec) == value);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(hex_of(encode(mp::timestamp{-1, 500000000})), "c70cff1dcd6500ffffffffffffffff");
    BOOST_TEST(parsed<mp::timestamp>(hex("c7 0c ff 1d cd 65 00 ff ff ff ff ff ff ff ff"), ec) ==
               (mp::timestamp{-1, 500000000}));
    BOOST_TEST(!ec);

    // Another extension type, or another kind, is a mismatch.
    both_fail<mp::timestamp>(hex("d6 05 00 00 00 00"), mp::errc::type_mismatch);
    both_fail<mp::timestamp>(hex("ce 00 00 00 00"), mp::errc::type_mismatch);
    // A bad timestamp: the recognizer refuses it, or the mapping under the opaque policy.
    both_fail<mp::timestamp>(hex("d7 ff ee 6b 28 00 00 00 00 00"), mp::errc::invalid_timestamp);
    mp::parse_options opaque{};
    opaque.timestamps = mp::timestamp_policy::opaque;
    mp::timestamp t{};
    ec = webcpp::codecs::decode_into(mp::formats::message_pack_t{.reading = opaque},
                                     mp::byte_view(hex("d7 ff ee 6b 28 00 00 00 00 00")), t)
             .error();
    BOOST_TEST(ec == mp::errc::invalid_timestamp);
    auto const short_stamp = hex("d5 ff 00 00");
    auto const doc = mp::parse_view(short_stamp, opaque);
    BOOST_TEST(doc.has_value());
    adapters::project(doc->root(), t, ec);
    BOOST_TEST(ec == mp::errc::invalid_timestamp);
}

void dynamic_keys() {
    error_code ec;
    std::map<std::int32_t, std::string> const value{{-33, "m"}, {0, "z"}, {300, "w"}};
    auto const out = encode(value);
    BOOST_TEST_EQ(hex_of(out), "83d0dfa16d00a17acd012ca177");
    BOOST_TEST((parsed<std::map<std::int32_t, std::string>>(out, ec) == value));
    BOOST_TEST(!ec);
    BOOST_TEST((projected<std::map<std::int32_t, std::string>>(out, ec) == value));
    BOOST_TEST(!ec);
    both_fail<std::map<std::int8_t, int>>(hex("81 cc 80 00"), mp::errc::integer_overflow);
    both_fail<std::map<std::int8_t, int>>(hex("81 a1 61 00"), mp::errc::type_mismatch);
    // The same key twice is refused by the unique map.
    both_fail<std::map<std::int8_t, int>>(hex("82 01 00 cc 01 00"), mp::errc::sink_rejected);
    both_fail<std::map<std::string, int>>(hex("82 a1 61 00 a1 61 01"), mp::errc::sink_rejected);
}

void deterministic_profile() {
    mp::encode_options options{};
    options.profile = mp::encoding_profile::deterministic;
    // Record keys in the order of their encodings: a4 "tags" before a5 "files".
    manifest m{
        .files = {{.name = "b", .size = 1}, {.name = "a", .size = 2}},
        .tags = {{"zz", "1"}, {"y", "2"}, {"xxx", "3"}, {"", "4"}},
    };
    auto const out = encode(m, options);
    BOOST_TEST_EQ(hex_of(out),
                  "82a47461677384a0a134a179a132a27a7aa131a3787878a133a566696c657392"
                  "82a46e616d65a162a66c656e6774680182a46e616d65a161a66c656e67746802");
    error_code ec;
    BOOST_TEST(parsed<manifest>(out, ec) == m);
    BOOST_TEST(!ec);

    // Integer keys sort by their minimal encodings: 00 < 7f < cc 80 < d0 df < ff.
    std::map<std::int32_t, bool> const keys{
        {-33, true}, {-1, true}, {0, true}, {127, true}, {128, true},
    };
    BOOST_TEST_EQ(hex_of(encode(keys, options)), "8500c37fc3cc80c3d0dfc3ffc3");
    // In compatibility mode a 32-byte key takes str16, still after shorter keys.
    options.compatibility = true;
    std::map<std::string, bool> const texts{{std::string(32, 'a'), true}, {"b", true}};
    std::string expected = "82a162c3da0020";
    for (int i = 0; i < 32; ++i) {
        expected += "61";
    }
    BOOST_TEST_EQ(hex_of(encode(texts, options)), expected + "c3");
}

void container_destinations() {
    // A decoded sequence receives the input count and needs no size of its own.
    unsized_list sequence;
    sequence.push_back(9);
    auto const numbers_input = hex("92 01 02");
    auto const status = webcpp::codecs::decode_into(mp::formats::message_pack,
                                                    mp::byte_view(numbers_input), sequence);
    BOOST_TEST(status.has_value());
    BOOST_TEST(sequence == (std::list<int>{1, 2}));

    error_code ec;
    auto const two =
        hex("92 82 a4 6e 61 6d 65 a1 61 a6 6c 65 6e 67 74 68 01"
            " 82 a4 6e 61 6d 65 a1 62 a6 6c 65 6e 67 74 68 02");
    boost::container::vector<file_entry> const expected{
        {.name = "a", .size = 1},
        {.name = "b", .size = 2},
    };
    BOOST_TEST(parsed<boost::container::vector<file_entry>>(two, ec) == expected);
    BOOST_TEST(!ec);
    BOOST_TEST(projected<boost::container::vector<file_entry>>(two, ec) == expected);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(hex_of(encode(expected)), hex_of(two));

    // A unique index refuses the second "a": sink_rejected, never a silent drop.
    unique_files files;
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(two), files).error();
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(files.size(), 2u);
    auto const twice =
        hex("92 82 a4 6e 61 6d 65 a1 61 a6 6c 65 6e 67 74 68 01"
            " 82 a4 6e 61 6d 65 a1 61 a6 6c 65 6e 67 74 68 02");
    ec =
        webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(twice), files).error();
    BOOST_TEST(ec == mp::errc::sink_rejected);
    BOOST_TEST_EQ(files.size(), 1u);
    auto doc = mp::parse_view(twice);
    unique_files viewed;
    adapters::project(doc->root(), viewed, ec);
    BOOST_TEST(ec == mp::errc::sink_rejected);
    BOOST_TEST_EQ(viewed.size(), 1u);
    BOOST_TEST_EQ(hex_of(encode(files)), "9182a46e616d65a161a66c656e67746801");

    // A sequence of a std::list keeps its order and its count.
    std::list<int> const listed{1, 2};
    BOOST_TEST_EQ(hex_of(encode(listed)), "920102");
    BOOST_TEST((parsed<std::list<int>>(hex("92 01 02"), ec) == listed));
    BOOST_TEST(!ec);

    // Root collections are cleared, then filled.
    std::vector<std::int64_t> numbers_out{9, 9, 9};
    ec = webcpp::codecs::decode_into(mp::formats::message_pack,
                                     mp::byte_view(hex("93 01 ff d0 80")), numbers_out)
             .error();
    BOOST_TEST(!ec);
    BOOST_TEST((numbers_out == std::vector<std::int64_t>{1, -1, -128}));
}

void framing_errors() {
    error_code ec;
    auto with_suffix = hex(model::file_entry_hex);
    with_suffix.push_back(std::byte{0xc0});
    file_entry out{};
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(with_suffix), out)
             .error();
    BOOST_TEST(ec == mp::errc::trailing_data);
    auto cut = hex(model::file_entry_hex);
    cut.pop_back();
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(cut), out).error();
    BOOST_TEST(ec == mp::errc::incomplete);
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(), out).error();
    BOOST_TEST(ec == mp::errc::incomplete);
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(hex("81 c1 c0")), out)
             .error();
    BOOST_TEST(ec == mp::errc::reserved_marker);
    // Explicit sizes preserve embedded zero bytes in strings and string views.
    std::string const chars("\x81\xa1\x61\x00", 4);
    std::map<std::string, int> m;
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, chars, m).error();
    BOOST_TEST(!ec);
    BOOST_TEST(m.at("a") == 0);
    ec = webcpp::codecs::decode_into(mp::formats::message_pack,
                                     std::string_view("\x81\xa1\x62\x00", 4), m)
             .error();
    BOOST_TEST(!ec);
    BOOST_TEST(m.at("b") == 0);
    // Budgets of the reader apply.
    mp::parse_options tight{};
    tight.max_depth = 1;
    std::vector<std::vector<int>> nested;
    ec = webcpp::codecs::decode_into(mp::formats::message_pack_t{.reading = tight},
                                     mp::byte_view(hex("91 91 01")), nested)
             .error();
    BOOST_TEST(ec == mp::errc::depth_limit_exceeded);
}

void staged_collections() {
    collection_defaults out;
    mp::parser_for<collection_defaults> parser(mp::parse_options(), &out);
    error_code ec;
    // Neither an empty list nor an empty map keeps a member's default contents.
    auto const empty = hex("82 a2 78 73 90 a4 74 61 67 73 80");
    (void)parser.write_some(false, mp::byte_view(empty), ec);
    BOOST_TEST(!ec && parser.done());
    BOOST_TEST(out.xs.empty() && out.tags.empty());

    // Replacing a default key must not look like a duplicate insertion.
    parser.reset();
    auto const filled = hex("82 a2 78 73 91 03 a4 74 61 67 73 81 a3 6f 6c 64 02");
    (void)parser.write_some(true, mp::byte_view(filled).first(5), ec);
    BOOST_TEST(!ec && out.xs.empty() && out.tags.empty());
    (void)parser.write_some(false, mp::byte_view(filled).subspan(5), ec);
    BOOST_TEST(!ec && parser.done());
    BOOST_TEST(out == (collection_defaults{.xs = {3}, .tags = {{"old", 2}}}));
}

void incremental() {
    auto const input = hex(model::manifest_hex);
    // Every split into two writes.
    for (std::size_t k = 0; k <= input.size(); ++k) {
        manifest out{};
        mp::parser_for<manifest> p(mp::parse_options(), &out);
        error_code ec;
        auto const first = p.write_some(true, mp::byte_view(input).first(k), ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(first, k);
        auto const second = p.write_some(false, mp::byte_view(input).subspan(k), ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(first + second, input.size());
        BOOST_TEST(p.done());
        BOOST_TEST(p.handler().done());
        BOOST_TEST(out == model::demo_manifest);
    }
    // One byte at a time, with a field whose default value must be replaced.
    auto const label = hex("81 a5 6c 61 62 65 6c a5 68 65 6c 6c 6f");
    defaults out{};
    mp::parser_for<defaults> p(mp::parse_options(), &out);
    error_code ec;
    for (std::size_t i = 0; i < label.size() && !ec; ++i) {
        (void)p.write_some(i + 1 < label.size(), mp::byte_view(label).subspan(i, 1), ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(out.label, "hello");
    // Text checked across fragments: a sequence split between writes is fine,
    // an invalid one fails wherever it is cut.
    auto const split = hex("81 a5 6c 61 62 65 6c a2 c3 a9");
    for (std::size_t k = 0; k <= split.size(); ++k) {
        defaults d{};
        mp::parser_for<defaults> q(mp::parse_options(), &d);
        error_code e2;
        (void)q.write_some(true, mp::byte_view(split).first(k), e2);
        (void)q.write_some(false, mp::byte_view(split).subspan(k), e2);
        BOOST_TEST(!e2);
        BOOST_TEST_EQ(d.label, "\xc3\xa9");
    }
    auto const bad = hex("81 a5 6c 61 62 65 6c a2 c3 28");
    for (std::size_t k = 0; k <= bad.size(); ++k) {
        defaults d{};
        mp::parser_for<defaults> q(mp::parse_options(), &d);
        error_code e2;
        (void)q.write_some(true, mp::byte_view(bad).first(k), e2);
        if (!e2) {
            (void)q.write_some(false, mp::byte_view(bad).subspan(k), e2);
        }
        BOOST_TEST(e2 == mp::errc::invalid_utf8);
    }
    // After reset the next root fills the destination again.
    p.reset();
    (void)p.write_some(false, mp::byte_view(hex("81 a5 6c 61 62 65 6c a1 78")), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(out.label, "x");
    // A typed failure is located like a syntax failure.
    mp::parser_for<file_entry> located(mp::parse_options(), nullptr);
    (void)located.write_some(false, mp::byte_view(hex(model::file_entry_hex)), ec);
    BOOST_TEST(ec == mp::errc::invalid_argument);
    file_entry entry{};
    mp::parser_for<file_entry> wrong(mp::parse_options(), &entry);
    (void)wrong.write_some(false,
                           mp::byte_view(hex("82 a4 6e 61 6d 65 01 a6 6c 65 6e 67 74 68 2a")), ec);
    BOOST_TEST(ec == mp::errc::type_mismatch);
    BOOST_TEST_EQ(wrong.error_offset(), 6u);
}

void opaque_names() {
    // A Latin-1 record name is written and matched as its bytes under the opaque policy.
    error_code ec;
    auto const out = test_support::take(
        webcpp::codecs::encode(mp::formats::basic_message_pack_t<mp::text_policy::opaque>(),
                               latin1_key{7}),
        ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(hex_of(out), "81a3e974e907");
    latin1_key back{};
    ec = webcpp::codecs::decode_into(mp::formats::basic_message_pack_t<mp::text_policy::opaque>(),
                                     mp::byte_view(out), back)
             .error();
    BOOST_TEST(!ec);
    BOOST_TEST(back == latin1_key{7});
    auto const doc = mp::parse_view(out);
    latin1_key viewed{};
    adapters::project<mp::text_policy::opaque>(doc->root(), viewed, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(viewed == latin1_key{7});
}

void projection_reserve() {
    // 16,384 empty maps: each element needs one byte, but a wide_record is
    // hundreds of bytes. Projection reserves at most 1 MiB ahead of the
    // elements, whatever the count; direct parsing reserves nothing.
    constexpr std::size_t n = 16384;
    bytes input = hex("dc 40 00");
    input.resize(input.size() + n, std::byte{0x80});
    auto const doc = mp::parse_view(input);
    BOOST_TEST(doc.has_value());
    BOOST_TEST(n * sizeof(wide_record) > (std::size_t{1} << 20u));
    largest_request projected_resource;
    std::pmr::vector<wide_record> out(&projected_resource);
    error_code ec;
    adapters::project(doc->root(), out, ec);
    BOOST_TEST(ec == mp::errc::missing_field);
    BOOST_TEST(out.empty());
    BOOST_TEST_LE(projected_resource.largest(), std::size_t{1} << 20u);
    largest_request parsed_resource;
    std::pmr::vector<wide_record> direct(&parsed_resource);
    ec = webcpp::codecs::decode_into(mp::formats::message_pack, mp::byte_view(input), direct)
             .error();
    BOOST_TEST(ec == mp::errc::missing_field);
    BOOST_TEST_EQ(parsed_resource.largest(), 0u);

    // Valid elements still arrive in full past the first reservation.
    bytes many = hex("dc 40 00");
    many.resize(many.size() + n, std::byte{0x2a});
    auto const numbers_doc = mp::parse_view(many);
    std::pmr::vector<std::uint8_t> values(&projected_resource);
    adapters::project(numbers_doc->root(), values, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(values.size(), n);
    BOOST_TEST(std::ranges::all_of(values, [](std::uint8_t v) { return v == 42; }));
}

/** Feed a typed parser in two writes split at k. */
template <class T>
error_code split_into(T& out, bytes const& input, std::size_t k, mp::parse_options const& options) {
    mp::parser_for<T> p(options, &out);
    error_code ec;
    (void)p.write_some(true, mp::byte_view(input).first(k), ec);
    if (!ec) {
        (void)p.write_some(false, mp::byte_view(input).subspan(k), ec);
    }
    if (!ec && !p.done()) {
        ec = mp::errc::incomplete;
    }
    return ec;
}

void fragmented_timestamps() {
    // Under the opaque policy the recognizer fragments a type -1 extension
    // like any other; the typed reader assembles it, so no split changes the
    // verdict. The default policy delivers it whole.
    mp::parse_options opaque{};
    opaque.timestamps = mp::timestamp_policy::opaque;

    struct stamp_case {
        std::string_view wire;
        mp::timestamp value;
    };

    auto const valid = std::to_array<stamp_case>({
        {.wire = "d6 ff 00 00 00 01", .value = {.seconds = 1, .nanoseconds = 0}},
        {
            .wire = "d7 ff a1 dc d7 c8 5a 4a f6 a5",
            .value = {.seconds = 1514862245, .nanoseconds = 678901234},
        },
        {
            .wire = "c7 0c ff 1d cd 65 00 ff ff ff ff ff ff ff ff",
            .value = {.seconds = -1, .nanoseconds = 500000000},
        },
    });
    for (auto const& c : valid) {
        auto const input = hex(c.wire);
        for (auto const& options : {opaque, mp::parse_options{}}) {
            for (std::size_t k = 0; k <= input.size(); ++k) {
                mp::timestamp t{};
                BOOST_TEST(!split_into(t, input, k, options));
                BOOST_TEST(t == c.value);
                stamped s{};
                auto const record = join(hex("81 a2 61 74"), input);
                BOOST_TEST(!split_into(s, record, k + 4, options));
                BOOST_TEST(s.at == c.value);
            }
        }
    }
    // Bad layouts fail the same way at every split: a length other than 4,
    // 8 or 12, and nanoseconds of one billion.
    for (auto const wire : {
             std::string_view("c7 05 ff 00 00 00 00 01"),
             std::string_view("c7 0c ff 3b 9a ca 00 00 00 00 00 00 00 00 00"),
         }) {
        auto const input = hex(wire);
        for (std::size_t k = 0; k <= input.size(); ++k) {
            mp::timestamp t{};
            BOOST_TEST(split_into(t, input, k, opaque) == mp::errc::invalid_timestamp);
        }
    }
}

/** A text or extension fragment as another producer could build it. */
wire::event fragment(wire::event_kind kind, std::string_view data, bool partial,
                     std::optional<std::uint64_t> count, std::uint64_t argument) {
    wire::event e{};
    e.kind = kind;
    e.subtype = kind == wire::event_kind::extension ? -1 : 0;
    e.data = wire::as_bytes(data);
    e.partial = partial;
    e.count = count;
    e.argument = argument;
    return e;
}

template <class T>
error_code offer(T& out, std::initializer_list<wire::event> events) {
    adapters::typed_reader<T> reader(out);
    error_code ec;
    for (auto const& e : events) {
        reader(e, ec);
        if (ec) {
            return ec;
        }
    }
    return reader.done() ? error_code{} : make_error_code(mp::errc::incomplete);
}

void interrupted_utf8() {
    // A short ASCII fragment cannot interrupt a multibyte sequence in a field name.
    auto const input = hex("81 a6 c3 61 62 63 64 a9 c0");
    defaults d{};
    mp::parser_for<defaults> p(mp::parse_options(), &d);
    error_code ec;
    (void)p.write_some(true, mp::byte_view(input).first(3), ec);
    BOOST_TEST(!ec);
    (void)p.write_some(true, mp::byte_view(input).subspan(3, 4), ec);
    BOOST_TEST(ec == mp::errc::invalid_utf8);
}

void foreign_fragments() {
    using wire::event_kind;
    // The library's convention: the total in count, the offset in argument.
    std::string text = "stale";
    BOOST_TEST(!offer(text, {fragment(event_kind::text, "ab", true, 4, 0),
                             fragment(event_kind::text, "cd", false, 4, 2)}));
    BOOST_TEST_EQ(text, "abcd");
    // A whole value with or without a total, as wire::make_text builds it.
    BOOST_TEST(!offer(text, {wire::make_text("whole")}));
    BOOST_TEST_EQ(text, "whole");
    BOOST_TEST(!offer(text, {fragment(event_kind::text, "xy", false, std::nullopt, 0)}));
    BOOST_TEST_EQ(text, "xy");
    // Fragments without the convention are refused, never truncated: offsets
    // left at zero leave the total unmet, and no total admits no fragment.
    BOOST_TEST(offer(text, {fragment(event_kind::text, "ab", true, 4, 0),
                            fragment(event_kind::text, "cd", false, 4, 0)}) ==
               mp::errc::invalid_state);
    BOOST_TEST(offer(text, {fragment(event_kind::text, "ab", true, std::nullopt, 0)}) ==
               mp::errc::invalid_state);
    // An offset that skips bytes, or a fragment beyond the total.
    BOOST_TEST(offer(text, {fragment(event_kind::text, "ab", true, 6, 0),
                            fragment(event_kind::text, "ef", false, 6, 4)}) ==
               mp::errc::invalid_state);
    BOOST_TEST(offer(text, {fragment(event_kind::text, "abc", false, 2, 0)}) ==
               mp::errc::invalid_state);
    // A second fragment cannot replace a malformed prefix or revise the announced length.
    BOOST_TEST(offer(text, {fragment(event_kind::text, "\xc3", true, 2, 0),
                            fragment(event_kind::text, "ok", false, 2, 0)}) ==
               mp::errc::invalid_state);
    BOOST_TEST(offer(text, {fragment(event_kind::text, "ab", true, 6, 0),
                            fragment(event_kind::text, "cd", false, 4, 2)}) ==
               mp::errc::invalid_state);
    BOOST_TEST(offer(text, {fragment(event_kind::text, "\xc3", true, 2, 0),
                            fragment(event_kind::text, "x", false, 2, 1)}) ==
               mp::errc::invalid_utf8);
    BOOST_TEST(!offer(text, {fragment(event_kind::text, "\xc3", true, 2, 0),
                             fragment(event_kind::text, "\xa9", false, 2, 1)}));
    BOOST_TEST_EQ(text, "\xc3\xa9");

    // A timestamp in fragments follows the same convention.
    std::string const p1("\x00\x00", 2);
    std::string const p2("\x00\x01", 2);
    mp::timestamp t{};
    BOOST_TEST(!offer(t, {fragment(event_kind::extension, p1, true, 4, 0),
                          fragment(event_kind::extension, p2, false, 4, 2)}));
    BOOST_TEST(t == (mp::timestamp{1, 0}));
    BOOST_TEST(offer(t, {fragment(event_kind::extension, p1, true, 4, 0),
                         fragment(event_kind::extension, p2, false, 4, 0)}) ==
               mp::errc::invalid_state);
    BOOST_TEST(offer(t, {fragment(event_kind::extension, p1, true, std::nullopt, 0)}) ==
               mp::errc::invalid_state);
}

/** A category with the identity the library fixes: "message_" in ASCII. */
class same_identity final : public boost::system::error_category {
public:
    constexpr same_identity() noexcept : error_category(0x6d6573736167655fULL) {}

    char const* name() const noexcept override { return "probe"; }

    std::string message(int /*ev*/) const override { return {}; }
};

void error_domain() {
    using b = adapters::detail::wire_binding;
    BOOST_TEST(b::error(wire::errc::type_mismatch) == mp::errc::type_mismatch);
    BOOST_TEST(b::error(wire::errc::integer_overflow) == mp::errc::integer_overflow);
    BOOST_TEST(b::error(wire::errc::missing_field) == mp::errc::missing_field);
    BOOST_TEST(b::error(wire::errc::unknown_field) == mp::errc::unknown_field);
    BOOST_TEST(b::error(wire::errc::duplicate_key) == mp::errc::duplicate_key);
    BOOST_TEST(b::error(wire::errc::sink_rejected) == mp::errc::sink_rejected);
    BOOST_TEST(b::error(wire::errc::unsupported_value) == mp::errc::unsupported_value);
    BOOST_TEST(b::error(wire::errc::invalid_text) == mp::errc::invalid_utf8);
    BOOST_TEST(b::error(wire::errc::invalid_state) == mp::errc::invalid_state);
    BOOST_TEST(b::error(wire::errc::insufficient_buffer) == mp::errc::insufficient_buffer);
    BOOST_TEST(b::error(wire::errc::output_limit_exceeded) == mp::errc::output_limit_exceeded);
    BOOST_TEST(b::error(wire::errc::unordered_keys) == mp::errc::unordered_keys);
    BOOST_TEST(b::error(wire::errc::incomplete) == mp::errc::incomplete);
    BOOST_TEST(b::error(wire::errc::unsupported_shape) == mp::errc::unsupported_shape);
    BOOST_TEST(b::error(wire::errc::stopped) == wire::errc::stopped);

    // The category: its name, its fixed identity and one name per stable value.
    auto const& category = mp::message_pack_category();
    BOOST_TEST_EQ(std::string_view(category.name()), "webcpp.message_pack");
    BOOST_TEST(category == same_identity{});
    BOOST_TEST(mp::make_error_code(mp::errc::success).category() == category);
    constexpr auto names = std::to_array<std::string_view>({
        "success",
        "incomplete",
        "reserved_marker",
        "invalid_timestamp",
        "trailing_data",
        "depth_limit_exceeded",
        "input_limit_exceeded",
        "payload_limit_exceeded",
        "item_limit_exceeded",
        "element_limit_exceeded",
        "invalid_utf8",
        "type_mismatch",
        "integer_overflow",
        "key_not_found",
        "index_out_of_range",
        "invalid_state",
        "invalid_argument",
        "handler_error",
        "insufficient_buffer",
        "output_limit_exceeded",
        "count_mismatch",
        "length_overflow",
        "invalid_width",
        "workspace_exhausted",
        "allocation_failure",
        "unsupported_value",
        "missing_field",
        "unknown_field",
        "duplicate_key",
        "sink_rejected",
        "unordered_keys",
        "unsupported_shape",
    });
    for (std::size_t i = 0; i < std::size(names); ++i) {
        BOOST_TEST_EQ(category.message(static_cast<int>(i)), names[i]);
    }
    BOOST_TEST_EQ(category.message(static_cast<int>(std::size(names))), "unknown_error");
    BOOST_TEST_EQ(static_cast<int>(mp::errc::unsupported_shape), 31);
}

}  // namespace

int main() {
    shared_fixtures();
    closed_records();
    integers();
    text_and_bytes();
    float_widths();
    timestamps();
    dynamic_keys();
    deterministic_profile();
    container_destinations();
    framing_errors();
    staged_collections();
    incremental();
    opaque_names();
    projection_reserve();
    fragmented_timestamps();
    foreign_fragments();
    interrupted_utf8();
    error_domain();
    return boost::report_errors();
}
