// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Whole-value conversion of Wire sources and destinations through
// webcpp::codecs with cbor::format: profiles, located diagnostics, strict
// framing, validation policy, projection policy from the context, sizing,
// and the precedence of an existing value_traits codec.

#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>

#include <webcpp/data_formats/cbor/adapters/context.hpp>
#include <webcpp/data_formats/cbor/adapters/diagnostics.hpp>

#include "wire_model.hpp"

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <cstdint>
#include <forward_list>
#include <limits>
#include <map>
#include <memory_resource>
#include <optional>
#include <string>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;
namespace codecs = webcpp::codecs;
namespace wire = webcpp::wire;
using boost::system::error_code;
using wire_test::hex;

namespace {
namespace local {
/** RFC 8949 section 4.2.1 orders text keys by encoded bytes, so z precedes aa. */
struct ordered_record {
    double aa{};
    std::string z;
};
BOOST_DESCRIBE_STRUCT(ordered_record, (), (aa, z))

/** A described type that also has a value_traits codec, which wins. */
struct both {
    std::uint64_t value{};
};
BOOST_DESCRIBE_STRUCT(both, (), (value))

/** An unsupported member: char has no CBOR mapping. */
struct unsupported {
    char letter{};
};
BOOST_DESCRIBE_STRUCT(unsupported, (), (letter))
}  // namespace local
}  // namespace

namespace webcpp::data_formats::cbor {
template <>
struct value_traits<local::both> {
    template <class Encoder, class Context>
    static basic_result<void, typename Encoder::traits_type> write(Encoder& encoder,
                                                                   local::both const& value,
                                                                   Context const& /*unused*/) {
        return encoder.unsigned_integer(value.value);
    }

    template <class Reader, class Context>
    static basic_result<local::both, typename Reader::traits_type> read(Reader& reader,
                                                                        Context const& /*unused*/) {
        auto const begin = reader.next();
        if (!begin) {
            return begin.error();
        }
        auto value = reader.next();
        if (!value) {
            return value.error();
        }
        auto const& event = *value;
        if (!event) {
            return reader.failure(errc::invalid_state);
        }
        auto const number = event->as_uint64();
        if (!number) {
            return number.error();
        }
        return local::both{*number};
    }
};
}  // namespace webcpp::data_formats::cbor

static_assert(codecs::encodable<model::manifest, cbor::format>);
static_assert(codecs::decodable<model::manifest, cbor::format>);
static_assert(codecs::encodable<std::map<std::int64_t, std::string>, cbor::format>);
static_assert(codecs::decodable<std::vector<std::byte>, cbor::format>);
static_assert(codecs::encodable<local::both, cbor::format>);
static_assert(codecs::decodable<local::both, cbor::format>);
static_assert(!codecs::encodable<local::unsupported, cbor::format>);
static_assert(!codecs::decodable<local::unsupported, cbor::format>);
static_assert(!codecs::encodable<std::multimap<std::string, int>, cbor::format>);

namespace {

/** A context that opens records to unknown keys. */
struct open_records {
    wire::project_options projection{.unknown = wire::unknown_keys::ignore};
};

cbor::format deterministic(std::array<std::uint8_t, 256>& keys) {
    cbor::format format;
    format.encoding.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    format.workspace.key_bytes = cbor::writable_bytes(keys);
    return format;
}

// A complete traversal must stop at the same failed operation as the
// resumable path, even when a short output splits a field from its value.
void direct_writes_match_incremental_failures() {
    auto const value = wire_test::sample_manifest();
    for (std::size_t n = 0; n <= 64; ++n) {
        std::array<std::uint8_t, 64> a{};
        auto b = a;
        cbor::bytes_encoder direct{cbor::span_sink(cbor::writable_bytes(a).first(n))};
        cbor::bytes_encoder incremental{cbor::span_sink(cbor::writable_bytes(b).first(n))};
        namespace binding = cbor::adapters::detail;
        binding::wire_writer<cbor::bytes_encoder, bool> writer{direct};
        auto const ok = wire::write_direct<binding::wire_binding>(value, writer);
        binding::wire_writer<cbor::bytes_encoder, bool> steps{incremental};
        wire::output_traversal<model::manifest, binding::wire_binding> cursor(value);
        while (!cursor.done() && cursor(steps)) {
        }
        auto const first = direct.finish();
        auto const second = incremental.finish();
        BOOST_TEST_EQ(ok, cursor.done());
        BOOST_TEST_EQ(first.has_value(), second.has_value());
        BOOST_TEST(a == b);
        BOOST_TEST_EQ(direct.bytes_written(), incremental.bytes_written());
        if (!first && !second) {
            BOOST_TEST(first.error().code == second.error().code);
            BOOST_TEST(first.error().stage == second.error().stage);
            if (!BOOST_TEST_EQ(first.error().path_size, second.error().path_size)) {
                return;
            }
            for (std::size_t i = 0; i != first.error().path_size; ++i) {
                BOOST_TEST(first.error().path[i].kind == second.error().path[i].kind);
                BOOST_TEST_EQ(first.error().path[i].index, second.error().path[i].index);
            }
        }
    }
}

// An adapter can supply the deterministic key arena lazily.
struct observed_format {
    using context_type = cbor::format::context_type;
    using traits_type = cbor::format::traits_type;
    using diagnostic_type = cbor::format::diagnostic_type;
    using format_identity = cbor::format::format_identity;
    static constexpr auto name = cbor::format::name;

    cbor::format base;
    mutable std::size_t requests{};

    [[nodiscard]] auto const& get_context() const noexcept { return base.get_context(); }

    [[nodiscard]] auto const& read_settings() const noexcept { return base.read_settings(); }

    [[nodiscard]] auto const& validation_settings() const noexcept {
        return base.validation_settings();
    }

    [[nodiscard]] auto const& encode_settings() const noexcept { return base.encode_settings(); }

    void begin_operation() const noexcept { base.begin_operation(); }

    void report(diagnostic_type const& error) const noexcept { base.report(error); }

    [[nodiscard]] cbor::encoding_workspace key_workspace() const {
        ++requests;
        return base.key_workspace();
    }
};

void general_skips_workspace() {
    observed_format format;
    auto const value = wire_test::sample_manifest();
    BOOST_TEST(codecs::encoded_size(format, value) > 0u);
    BOOST_TEST(codecs::encode(format, value).has_value());
    BOOST_TEST_EQ(format.requests, 0u);
    std::array<std::uint8_t, 256> keys{};
    format.base.encoding.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    format.base.workspace.key_bytes = cbor::writable_bytes(keys);
    BOOST_TEST(codecs::encode(format, value).has_value());
    BOOST_TEST(format.requests > 0u);
}

void reuse_preserves_prefix() {
    auto value = wire_test::sample_manifest();
    std::array<std::uint8_t, 256> keys{};
    std::pmr::monotonic_buffer_resource resource;
    std::pmr::vector<std::uint8_t> buffer(&resource);
    buffer.reserve(256);
    buffer.push_back(42);
    auto const* const start = buffer.data();
    std::optional<cbor::diagnostic> issue;
    auto const format = cbor::adapters::with_diagnostics(deterministic(keys), issue);
    auto const appended = codecs::encode(format, value, codecs::tokens::reuse(buffer));
    if (!BOOST_TEST(appended.has_value())) {
        return;
    }
    BOOST_TEST(buffer.data() == start);
    BOOST_TEST(std::ranges::equal(cbor::bytes_view(buffer).subspan(1),
                                  hex(wire_test::manifest_deterministic)));
    BOOST_TEST_EQ(buffer.front(), 42U);
    auto const before = buffer;
    value.files.back().name = "\xff";
    auto const failed = codecs::encode(format, value, codecs::tokens::reuse(buffer));
    BOOST_TEST(!failed && failed.error() == cbor::errc::invalid_utf8);
    BOOST_TEST(buffer == before);
    BOOST_TEST(issue && issue->path_size == 3 && issue->path[1].index == 1);

    cbor::format limited;
    limited.encoding.max_output_bytes = 2;
    auto const small = cbor::adapters::with_diagnostics(limited, issue);
    auto const refused = codecs::encode(small, value, codecs::tokens::reuse(buffer));
    BOOST_TEST(!refused && refused.error() == codecs::error::input_too_long);
    BOOST_TEST(!issue);
    BOOST_TEST(buffer == before);
    buffer.clear();
    value = wire_test::sample_manifest();
    auto const retry = codecs::encode(format, value, codecs::tokens::reuse(buffer));
    BOOST_TEST(retry && !issue && buffer.data() == start);
    BOOST_TEST(std::ranges::equal(buffer, hex(wire_test::manifest_deterministic)));
}

template <class T>
void check_policies(T const& value) {
    std::array<std::uint8_t, 256> keys{};
    for (auto const& format : {cbor::format(), deterministic(keys)}) {
        auto const exact = codecs::encode(format, value, codecs::tokens::exact);
        auto const grown = codecs::encode(format, value, codecs::tokens::dynamic);
        auto const hint = codecs::encode(format, value, codecs::tokens::reserve(1));
        auto const roomy = codecs::encode(format, value, codecs::tokens::reserve(512));
        if (BOOST_TEST(exact && grown && hint && roomy)) {
            BOOST_TEST(*exact == *grown);
            BOOST_TEST(*exact == *hint);
            BOOST_TEST(*exact == *roomy);
            BOOST_TEST_GE(roomy->capacity(), 512U);
        }
    }
}

void owning_strategies_agree() {
    check_policies(wire_test::sample_manifest());
    check_policies(std::vector<std::byte>(257, std::byte{0xff}));
    check_policies(std::vector<std::int64_t>{
        -25,
        -24,
        0,
        23,
        24,
        255,
        256,
        65535,
        65536,
        INT64_MIN,
        INT64_MAX,
    });
    check_policies(std::vector<double>{1.5, -0.0, 1e300});
    check_policies(std::map<std::string, bool>{{"b", true}, {"aa", false}});
    check_policies(std::string{});
    std::optional<cbor::diagnostic> issue;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), issue);
    auto const failed = codecs::encode(format, std::string("\xe2\x82"), codecs::tokens::dynamic);
    BOOST_TEST(!failed && failed.error() == cbor::errc::invalid_utf8);
    BOOST_TEST(issue && issue->stage == cbor::error_stage::text);
    auto const success = codecs::encode(format, std::string("ok"), codecs::tokens::reserve(8));
    BOOST_TEST(success && !issue);
}

// The streaming encoder is an independent oracle for the general Wire path.
// Test limits on headers, payloads and closing boundaries, including bad UTF-8.
template <class T>
void compare_with_encoder(T const& value, cbor::encode_options options) {
    std::array<std::uint8_t, 512> storage{};
    cbor::bytes_encoder reference{cbor::span_sink(storage), options};
    auto const written = cbor::adapters::write(reference, value);
    auto const complete = reference.finish();
    cbor::format base;
    base.encoding = options;
    std::optional<cbor::diagnostic> issue;
    auto const format = cbor::adapters::with_diagnostics(base, issue);
    auto const measured = codecs::encoded_size(format, value);
    BOOST_TEST(!issue);
    auto const actual = codecs::encode(format, value, codecs::tokens::dynamic);
    if (written && complete) {
        BOOST_TEST_EQ(measured, *complete);
        BOOST_TEST(!issue);
        if (BOOST_TEST(actual.has_value())) {
            BOOST_TEST(std::ranges::equal(*actual, cbor::bytes_view(storage).first(*complete)));
        }
        return;
    }
    if (!BOOST_TEST(!complete && !actual)) {
        return;
    }
    auto const& error = complete.error();
    if (error.code == cbor::errc::size_limit) {
        BOOST_TEST_EQ(measured, (std::numeric_limits<std::size_t>::max)());
        BOOST_TEST(actual.error() == codecs::error::input_too_long);
        BOOST_TEST(!issue);
        return;
    }
    BOOST_TEST_EQ(measured, 0U);
    if (!BOOST_TEST(issue.has_value())) {
        return;
    }
    BOOST_TEST(actual.error() == error.code);
    BOOST_TEST(issue->code == error.code && issue->stage == error.stage);
    BOOST_TEST_EQ(issue->path_truncated, error.path_truncated);
    if (!BOOST_TEST_EQ(issue->path_size, error.path_size)) {
        return;
    }
    for (std::size_t i = 0; i != error.path_size; ++i) {
        BOOST_TEST(issue->path[i].kind == error.path[i].kind);
        BOOST_TEST_EQ(issue->path[i].index, error.path[i].index);
    }
}

void complete_limits() {
    auto const good = wire_test::sample_manifest();
    auto bad = good;
    bad.files.back().name = "\xff";
    auto incomplete = good;
    incomplete.files.back().name = "\xe2\x82";
    for (std::size_t i = 0; i <= 64; ++i) {
        compare_with_encoder(good, {.max_output_bytes = i});
        compare_with_encoder(bad, {.max_output_bytes = i});
        compare_with_encoder(incomplete, {.max_output_bytes = i});
    }
    for (std::size_t i = 0; i != 8; ++i) {
        compare_with_encoder(good, {.max_depth = i});
        compare_with_encoder(good, {.max_string_bytes = i});
    }
    compare_with_encoder(good, {.max_depth = cbor::default_traits::max_depth + 1});
    compare_with_encoder(good, {.max_tags_per_item = cbor::default_traits::max_tags_per_item + 1});
    compare_with_encoder(std::map<std::string, bool>{{"\xff", true}}, {});
    compare_with_encoder(std::forward_list<int>{1, 24, -5}, {});
    compare_with_encoder(std::array<bool, 2>{true, false}, {});
}

// Record how many times the public API starts reading the source.
struct observed_range {
    std::array<std::int64_t, 3> values{23, -25, 65536};
    std::size_t& starts;

    [[nodiscard]] auto begin() const {
        ++starts;
        return values.begin();
    }

    [[nodiscard]] auto end() const { return values.end(); }

    [[nodiscard]] std::size_t size() const { return values.size(); }
};

void traversal_counts() {
    std::size_t starts{};
    observed_range const source{.starts = starts};
    cbor::format const format;
    auto const expected = hex("83 17 38 18 1a 00 01 00 00");
    BOOST_TEST_EQ(codecs::encoded_size(format, source), expected.size());
    BOOST_TEST_EQ(starts, 1U);
    starts = 0;
    auto const exact = codecs::encode(format, source, codecs::tokens::exact);
    BOOST_TEST(exact && *exact == expected);
    BOOST_TEST_EQ(starts, 2U);
    starts = 0;
    auto const grown = codecs::encode(format, source, codecs::tokens::dynamic);
    BOOST_TEST(grown && *grown == expected);
    BOOST_TEST_EQ(starts, 1U);
    starts = 0;
    std::vector<std::uint8_t> buffer;
    auto const reused = codecs::encode(format, source, codecs::tokens::reuse(buffer));
    BOOST_TEST(reused && buffer == expected);
    BOOST_TEST_EQ(starts, 1U);
    for (std::size_t i = 0; i <= 10; ++i) {
        compare_with_encoder(std::forward_list<int>{1, 24, -5}, {.max_output_bytes = i});
    }
}

void round_trips() {
    auto const value = wire_test::sample_manifest();
    std::array<std::uint8_t, 256> keys{};
    auto const format = deterministic(keys);
    auto const bytes = codecs::encode(format, value);
    BOOST_TEST(bytes.has_value());
    if (!bytes) {
        return;
    }
    BOOST_TEST(*bytes == hex(wire_test::manifest_deterministic));
    BOOST_TEST_EQ(codecs::encoded_size(format, value), bytes->size());
    auto const back = codecs::decode<model::manifest>(cbor::format(), *bytes);
    BOOST_TEST(back.has_value() && *back == value);
    // General profile: declaration order.
    auto const general = codecs::encode(cbor::format(), value);
    BOOST_TEST(general.has_value() && *general == hex(wire_test::manifest_general));
    // Leaves at the root.
    auto const text = codecs::encode(cbor::format(), std::string("hi"));
    BOOST_TEST(text.has_value() && *text == hex("62 68 69"));
    auto const number = codecs::decode<std::int64_t>(cbor::format(), hex("38 63"));
    BOOST_TEST(number.has_value() && *number == -100);
    auto const blob = codecs::decode<std::vector<std::byte>>(cbor::format(), hex("42 01 02"));
    BOOST_TEST(blob.has_value() && blob->size() == 2U);
}

/** Decode a file entry with a diagnostic collector; the published diagnostic. */
std::optional<cbor::diagnostic> decode_failure(std::vector<std::uint8_t> const& input,
                                               std::optional<cbor::errc> expected) {
    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    auto const decoded = codecs::decode<model::file_entry>(format, input);
    BOOST_TEST(!decoded.has_value());
    if (expected) {
        BOOST_TEST(!decoded && decoded.error() == *expected);
    }
    return collector;
}

void located_decode_diagnostics() {
    // A mapping failure: "length" holds a negative integer at offset 15.
    auto const negative = decode_failure(hex("a2 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 20"),
                                         cbor::errc::number_out_of_range);
    BOOST_TEST(negative && negative->stage == cbor::error_stage::conversion);
    BOOST_TEST(negative && negative->offset == 15U);
    BOOST_TEST(negative && negative->path_size == 1U);
    BOOST_TEST(negative && negative->path[0].kind == cbor::path_kind::map_value);
    BOOST_TEST(negative && negative->path[0].index == 1U);
    // A missing field is reported at the end of its record.
    auto const input = hex("a1 64 6e 61 6d 65 61 61");
    auto const missing = decode_failure(input, std::nullopt);
    BOOST_TEST(missing && missing->code == wire::errc::missing_field);
    BOOST_TEST(missing && missing->offset == input.size());
    // A syntax failure keeps the parser's own diagnostic.
    auto const truncated = decode_failure(hex("a2 64 6e 61 6d 65 61"), cbor::errc::unexpected_eof);
    BOOST_TEST(truncated && truncated->stage == cbor::error_stage::syntax);
    // Trailing bytes after the root.
    auto trailing = hex("a2 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 01");
    trailing.push_back(0xf6);
    auto const framed = decode_failure(trailing, cbor::errc::trailing_data);
    BOOST_TEST(framed && framed->offset == trailing.size() - 1);
}

/** Decode a T with a diagnostic collector; the published diagnostic. */
template <class T>
std::optional<cbor::diagnostic> refusal(std::vector<std::uint8_t> const& input,
                                        cbor::errc expected) {
    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    auto const decoded = codecs::decode<T>(format, input);
    BOOST_TEST(!decoded.has_value());
    BOOST_TEST(!decoded && decoded.error() == expected);
    BOOST_TEST(collector && collector->code == expected);
    return collector;
}

void tagged_values_are_refused() {
    // Typed parsing refuses a tag at the tag's own offset, wherever it
    // appears: a leaf, an element, a record, a record value and a map key.
    auto const leaf = refusal<std::uint64_t>(hex("c1 1a 51 4b 67 b0"), cbor::errc::type_mismatch);
    BOOST_TEST(leaf && leaf->offset == 0U);
    auto const element = refusal<std::vector<int>>(hex("82 01 c1 02"), cbor::errc::type_mismatch);
    BOOST_TEST(element && element->offset == 2U);
    BOOST_TEST(element && element->path_size == 1U && element->path[0].index == 1U);
    auto const record = refusal<model::file_entry>(
        hex("c0 a2 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 01"), cbor::errc::type_mismatch);
    BOOST_TEST(record && record->offset == 0U);
    auto const value = refusal<model::file_entry>(
        hex("a2 64 6e 61 6d 65 c0 61 61 66 6c 65 6e 67 74 68 01"), cbor::errc::type_mismatch);
    BOOST_TEST(value && value->offset == 6U);
    auto const key =
        refusal<std::map<std::string, int>>(hex("a1 c0 61 61 01"), cbor::errc::type_mismatch);
    BOOST_TEST(key && key->offset == 1U);
    auto const field =
        refusal<model::file_entry>(hex("a1 c0 64 6e 61 6d 65 61 61"), cbor::errc::type_mismatch);
    BOOST_TEST(field && field->offset == 1U);
}

// A malformed byte rejects the payload before conversion. A valid prefix ending
// mid-scalar is rejected at the chunk boundary, after the payload callback.
void long_text_error_order() {
    auto input = hex("81 7a 00 01 00 00");
    auto const start = input.size();
    input.insert(input.end(), 65536U, 'x');
    input.back() = 0xff;
    auto const malformed = refusal<std::vector<int>>(input, cbor::errc::invalid_utf8);
    BOOST_TEST(malformed && malformed->stage == cbor::error_stage::text);
    BOOST_TEST(malformed && malformed->offset == input.size() - 1 && malformed->item_offset == 1U);
    BOOST_TEST(malformed && malformed->path_size == 1U &&
               malformed->path[0].kind == cbor::path_kind::array_element &&
               malformed->path[0].index == 0U);
    input.back() = 0xc2;
    auto const conversion = refusal<std::vector<int>>(input, cbor::errc::type_mismatch);
    BOOST_TEST(conversion && conversion->stage == cbor::error_stage::conversion);
    BOOST_TEST(conversion && conversion->offset == start && conversion->item_offset == 1U);
    auto const incomplete = refusal<std::vector<std::string>>(input, cbor::errc::invalid_utf8);
    BOOST_TEST(incomplete && incomplete->stage == cbor::error_stage::text);
    BOOST_TEST(incomplete && incomplete->offset == input.size() && incomplete->item_offset == 1U);
    BOOST_TEST(incomplete && incomplete->path_size == 1U &&
               incomplete->path[0].kind == cbor::path_kind::array_element &&
               incomplete->path[0].index == 0U);
}

// A completed destination does not imply that the final native boundary passed.
void final_root_boundary() {
    auto const incomplete = hex("61 c2 01");
    auto const text = refusal<std::string>(incomplete, cbor::errc::invalid_utf8);
    BOOST_TEST(text && text->stage == cbor::error_stage::text && text->path_size == 0U);
    BOOST_TEST(text && text->offset == 2U && text->item_offset == 0U);
    auto const conversion = refusal<int>(incomplete, cbor::errc::type_mismatch);
    BOOST_TEST(conversion && conversion->stage == cbor::error_stage::conversion);
    BOOST_TEST(conversion && conversion->offset == 1U && conversion->item_offset == 0U);
    auto const malformed = refusal<int>(hex("61 ff"), cbor::errc::invalid_utf8);
    BOOST_TEST(malformed && malformed->offset == 1U && malformed->item_offset == 0U);

    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    std::vector<std::byte> bytes;
    auto const trailing = codecs::decode_into(format, hex("41 ff 01"), bytes);
    BOOST_TEST(!trailing && trailing.error() == cbor::errc::trailing_data);
    BOOST_TEST(collector && collector->stage == cbor::error_stage::syntax);
    BOOST_TEST(collector && collector->offset == 2U && collector->item_offset == 2U);
    auto const valid = codecs::decode_into(format, hex("5f 41 41 41 42 ff"), bytes);
    BOOST_TEST(valid && !collector && bytes.size() == 2U);
    BOOST_TEST(bytes.size() == 2U && bytes[0] == std::byte{0x41} && bytes[1] == std::byte{0x42});
}

// Exercise every argument width for both integer majors in one typed read.
void integer_widths() {
    using values = std::vector<std::int64_t>;
    auto input =
        hex("8a 17 18 18 19 01 00 1a 00 01 00 00 1b 00 00 00 01 00 00 00 00 "
            "37 38 18 39 01 00 3a 00 01 00 00 3b 00 00 00 01 00 00 00 00");
    values const expected{23, 24, 256, 65536, 4294967296LL, -24, -25, -257, -65537, -4294967297LL};
    auto const decoded = codecs::decode<values>(cbor::format(), input);
    BOOST_TEST(decoded && *decoded == expected);
    while (!input.empty()) {
        input.pop_back();
        auto const cut = refusal<values>(input, cbor::errc::unexpected_eof);
        BOOST_TEST(cut && cut->offset == input.size());
    }
    auto const ranged =
        refusal<values>(hex("81 1b 80 00 00 00 00 00 00 00"), cbor::errc::number_out_of_range);
    BOOST_TEST(ranged && ranged->offset == 1U && ranged->item_offset == 1U);
}

void malformed_record_keys() {
    // Invalid UTF-8 in a record key is located at the offending byte, under
    // both policies; projection reports the same code.
    auto const open = cbor::adapters::with_context(cbor::format(), open_records{});
    auto const definite = hex("a2 61 ff 61 61 66 6c 65 6e 67 74 68 01");
    auto const chunked = hex("a2 7f 61 6e 61 ff ff 61 61 66 6c 65 6e 67 74 68 01");
    auto const closed_definite = refusal<model::file_entry>(definite, cbor::errc::invalid_utf8);
    BOOST_TEST(closed_definite && closed_definite->offset == 2U);
    auto const closed_chunked = refusal<model::file_entry>(chunked, cbor::errc::invalid_utf8);
    BOOST_TEST(closed_chunked && closed_chunked->offset == 5U);
    for (auto const& input : {definite, chunked}) {
        auto const ignored = codecs::decode<model::file_entry>(open, input);
        BOOST_TEST(!ignored && ignored.error() == cbor::errc::invalid_utf8);
    }
}

void located_encode_diagnostics() {
    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    model::file_entry const invalid{.name = "\xff", .size = 1};
    // A size query never touches the collector.
    BOOST_TEST(codecs::encoded_size(format, invalid) == 0U);
    BOOST_TEST(!collector.has_value());
    // An encode failure is reported.
    auto const encoded = codecs::encode(format, invalid);
    BOOST_TEST(!encoded.has_value() && encoded.error() == cbor::errc::invalid_utf8);
    BOOST_TEST(collector.has_value() && collector->stage == cbor::error_stage::text);
}

// Literal encodings catch errors shared by the counting and writing paths.
void static_keys_and_limits() {
    local::ordered_record const value{.aa = -0.0, .z = std::string("a\0b", 3)};
    auto const ordinary = codecs::encode(cbor::format(), value);
    BOOST_TEST(ordinary &&
               *ordinary == hex("a2 62 61 61 fb 80 00 00 00 00 00 00 00 61 7a 63 61 00 62"));
    auto const expected = hex("a2 61 7a 63 61 00 62 62 61 61 f9 80 00");
    using native = codecs::value_codec<cbor::format, local::ordered_record>;
    for (auto const profile : {
             cbor::encoding_profile::rfc8949_core_deterministic,
             cbor::encoding_profile::rfc8949_length_first,
         }) {
        std::array<std::uint8_t, 5> keys{};
        cbor::format format;
        format.encoding.profile = profile;
        format.workspace.key_bytes = keys;
        auto const bytes = codecs::encode(format, value);
        BOOST_TEST(bytes && *bytes == expected);
        BOOST_TEST_EQ(codecs::encoded_size(format, value), expected.size());
        auto const encoded_float = codecs::encode(format, 1000000.5);
        BOOST_TEST(encoded_float && *encoded_float == hex("fa 49 74 24 08"));
        std::array<std::uint8_t, 13> output{};
        output.fill(0x5a);
        auto const original = output;
        auto const short_span =
            native::encode(format, value, cbor::writable_bytes(output).first(12));
        BOOST_TEST(!short_span && short_span.error() == cbor::errc::output_too_small);
        BOOST_TEST(output == original);
        // The current and preceding encoded keys need five simultaneous bytes.
        format.workspace.key_bytes = cbor::writable_bytes(keys).first(4);
        BOOST_TEST_EQ(codecs::encoded_size(format, value), 0U);
        auto const refused = native::encode(format, value, output);
        BOOST_TEST(!refused && refused.error() == cbor::errc::workspace_too_small);
        BOOST_TEST(output == original);
    }
}

// Integer keys distinguish the two RFC 8949 profiles. The outer key stays
// live while the nested map compares its first and second keys.
void dynamic_keys_and_limits() {
    std::map<std::int64_t, int> const items{{24, 1}, {-1, 2}};
    std::map<std::string, std::map<std::int64_t, int>> const nested{{"x", items}};
    for (auto const profile : {
             cbor::encoding_profile::rfc8949_core_deterministic,
             cbor::encoding_profile::rfc8949_length_first,
         }) {
        auto const core = profile == cbor::encoding_profile::rfc8949_core_deterministic;
        auto const check = [profile](auto const& value, std::size_t capacity,
                                     auto const& expected) {
            std::array<std::uint8_t, 5> keys{};
            cbor::format format;
            format.encoding.profile = profile;
            format.workspace.key_bytes = cbor::writable_bytes(keys).first(capacity);
            BOOST_TEST_EQ(codecs::encoded_size(format, value), expected.size());
            auto const bytes = codecs::encode(format, value);
            BOOST_TEST(bytes && *bytes == expected);
            format.workspace.key_bytes = cbor::writable_bytes(keys).first(capacity - 1);
            BOOST_TEST_EQ(codecs::encoded_size(format, value), 0U);
            auto const refused = codecs::encode(format, value);
            BOOST_TEST(!refused && refused.error() == cbor::errc::workspace_too_small);
        };
        check(items, 3, hex(core ? "a2 18 18 01 20 02" : "a2 20 02 18 18 01"));
        check(nested, 5, hex(core ? "a1 61 78 a2 18 18 01 20 02" : "a1 61 78 a2 20 02 18 18 01"));
    }
}

void output_capacity_and_sizes() {
    model::file_entry const entry{.name = "demo", .size = 42};
    std::array<std::uint8_t, 4> small{};
    auto const short_output = codecs::encode(cbor::format(), entry, cbor::writable_bytes(small));
    BOOST_TEST(!short_output.has_value());
    BOOST_TEST((small == std::array<std::uint8_t, 4>{}));
    std::array<std::uint8_t, 64> enough{};
    auto const written = codecs::encode(cbor::format(), entry, cbor::writable_bytes(enough));
    BOOST_TEST(written.has_value() && *written == 20U);
    // A size refusal is SIZE_MAX, any other failure zero.
    cbor::format limited;
    limited.encoding.max_output_bytes = 4;
    BOOST_TEST_EQ(codecs::encoded_size(limited, entry), (std::numeric_limits<std::size_t>::max)());
    cbor::format no_keys;
    no_keys.encoding.profile = cbor::encoding_profile::rfc8949_length_first;
    BOOST_TEST_EQ(codecs::encoded_size(no_keys, entry), 0U);
}

void validation_policy() {
    // Out of deterministic order: accepted by default, refused when the
    // format asks for the core deterministic profile.
    auto const unordered = hex("a2 66 6c 65 6e 67 74 68 01 64 6e 61 6d 65 61 61");
    BOOST_TEST(codecs::decode<model::file_entry>(cbor::format(), unordered).has_value());
    cbor::format strict;
    strict.validation.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    auto const refused = codecs::decode<model::file_entry>(strict, unordered);
    BOOST_TEST(!refused.has_value() && refused.error() == cbor::errc::non_deterministic_encoding);
    // Strict decoding reads every byte: invalid UTF-8 in an ignored entry fails.
    auto const ignored = hex("a3 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 01 61 78 61 ff");
    auto const open = cbor::adapters::with_context(cbor::format(), open_records{});
    auto const utf8 = codecs::decode<model::file_entry>(open, ignored);
    BOOST_TEST(!utf8.has_value() && utf8.error() == cbor::errc::invalid_utf8);
    // The context's projection policy opens records.
    auto const unknown = hex("a3 64 6e 61 6d 65 61 61 66 6c 65 6e 67 74 68 01 61 78 82 01 02");
    auto const closed = codecs::decode<model::file_entry>(cbor::format(), unknown);
    BOOST_TEST(!closed.has_value() && closed.error() == wire::errc::unknown_field);
    auto const opened = codecs::decode<model::file_entry>(open, unknown);
    BOOST_TEST(opened.has_value() && *opened == (model::file_entry{"a", 1}));
    // Read limits apply.
    cbor::format shallow;
    shallow.reading.max_depth = 1;
    auto const nested = codecs::decode<model::manifest>(shallow, hex(wire_test::manifest_general));
    BOOST_TEST(!nested.has_value() && nested.error() == cbor::errc::depth_limit);
}

void direct_input_budget() {
    // Given the complete encoding of [1, 2] and an existing destination.
    constexpr std::array<std::uint8_t, 3> input{0x82, 0x01, 0x02};
    std::pmr::monotonic_buffer_resource resource;
    std::pmr::vector<int> rows(&resource);
    rows.reserve(8);
    auto const* const storage = rows.data();
    auto const capacity = rows.capacity();
    std::optional<cbor::diagnostic> collector;

    for (auto const profile :
         {cbor::encoding_profile::general, cbor::encoding_profile::rfc8949_core_deterministic}) {
        rows.assign({9, 8});
        cbor::format settings;
        settings.validation.profile = profile;
        settings.reading.max_input_bytes = input.size() - 1;
        auto const limited = cbor::adapters::with_diagnostics(settings, collector);

        // When the second element lies beyond the input budget, reject the entire span.
        auto const refused = codecs::decode_into(limited, input, rows);
        BOOST_TEST(!refused && refused.error() == cbor::errc::size_limit);
        BOOST_TEST(collector && collector->code == cbor::errc::size_limit);
        BOOST_TEST(collector && collector->stage == cbor::error_stage::resource);
        BOOST_TEST(collector && collector->offset == 0U && collector->item_offset == 0U);
        BOOST_TEST(collector && collector->path_size == 0U);
        BOOST_TEST(rows.size() == 2U && rows[0] == 9 && rows[1] == 8);
        BOOST_TEST(rows.data() == storage && rows.capacity() == capacity);
        BOOST_TEST(rows.get_allocator().resource() == &resource);
        auto const owned = codecs::decode<std::vector<int>>(limited, input);
        BOOST_TEST(!owned && owned.error() == cbor::errc::size_limit);
        BOOST_TEST(collector && collector->offset == 0U);

        // Invalid settings take precedence even for an oversized input.
        rows.assign({9, 8});
        cbor::format invalid = settings;
        invalid.reading.max_depth = cbor::default_traits::max_depth + 1;
        auto const rejected =
            codecs::decode_into(cbor::adapters::with_diagnostics(invalid, collector), input, rows);
        BOOST_TEST(!rejected && rejected.error() == cbor::errc::invalid_options);
        BOOST_TEST(collector && collector->code == cbor::errc::invalid_options);
        BOOST_TEST(rows.size() == 2U && rows[0] == 9 && rows[1] == 8);

        // Then a retry at the exact limit replaces the values in the same storage.
        settings.reading.max_input_bytes = input.size();
        auto const exact = cbor::adapters::with_diagnostics(settings, collector);
        BOOST_TEST(codecs::decode_into(exact, input, rows).has_value());
        BOOST_TEST(!collector);
        BOOST_TEST(rows.size() == 2U && rows[0] == 1 && rows[1] == 2);
        BOOST_TEST(rows.data() == storage && rows.capacity() == capacity);
        BOOST_TEST(rows.get_allocator().resource() == &resource);
    }
}

void value_traits_precedence() {
    // The value_traits codec writes a bare integer, not a one-field map.
    auto const bytes = codecs::encode(cbor::format(), local::both{7});
    BOOST_TEST(bytes.has_value() && *bytes == hex("07"));
    auto const back = codecs::decode<local::both>(cbor::format(), hex("07"));
    BOOST_TEST(back.has_value() && back->value == 7U);
    // The Wire mapping of the same type is still available through write.
    error_code ec;
    BOOST_TEST(wire_test::encode(local::both{7}, {}, ec) == hex("a1 65 76 61 6c 75 65 07"));
}

void composed_sizes() {
    // encode_for_size never reports, so a composition can size silently.
    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    std::array<std::uint8_t, 64> scratch{};
    using codec = codecs::value_codec<decltype(format), model::file_entry>;
    auto const sized = codec::encode_for_size(format, model::file_entry{.name = "\xff", .size = 1},
                                              cbor::writable_bytes(scratch));
    BOOST_TEST(!sized.has_value());
    BOOST_TEST(!collector.has_value());
}

// A direct codec call does not imply a successful size check. A zero size
// from the public sizing phase must still report the original nested failure.
void checked_and_direct_writes_preserve_refusals() {
    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    using codec = codecs::value_codec<decltype(format), model::manifest>;
    model::manifest value{.files = {{.name = "ok"}, {.name = "\xff"}}};
    std::array<std::uint8_t, 128> output{};
    output.fill(0xa5);
    auto const original = output;
    auto const direct = codec::encode(format, value, output);
    BOOST_TEST(!direct && direct.error() == cbor::errc::invalid_utf8);
    BOOST_TEST(output == original);
    collector.reset();
    auto const invalid = codecs::encode(format, value, cbor::writable_bytes(output));
    BOOST_TEST(!invalid && invalid.error() == cbor::errc::invalid_utf8);
    BOOST_TEST(output == original);
    if (BOOST_TEST(collector && collector->path_size == 3U)) {
        BOOST_TEST(collector->path[0].kind == cbor::path_kind::map_value);
        BOOST_TEST(collector->path[1].kind == cbor::path_kind::array_element);
        BOOST_TEST_EQ(collector->path[1].index, 1U);
        BOOST_TEST(collector->path[2].kind == cbor::path_kind::map_value);
    }
    value.files[1].name = "recovered";
    auto const small = codec::encode(format, value, cbor::writable_bytes(output).first(4));
    BOOST_TEST(!small && small.error() == cbor::errc::output_too_small);
    BOOST_TEST(output == original);
    auto const retry = codecs::encode(format, value, cbor::writable_bytes(output));
    BOOST_TEST(retry && *retry == codecs::encoded_size(format, value));
    BOOST_TEST(!collector.has_value());
}

}  // namespace

int main() {
    checked_and_direct_writes_preserve_refusals();
    direct_writes_match_incremental_failures();
    general_skips_workspace();
    reuse_preserves_prefix();
    owning_strategies_agree();
    complete_limits();
    traversal_counts();
    round_trips();
    located_decode_diagnostics();
    tagged_values_are_refused();
    integer_widths();
    malformed_record_keys();
    long_text_error_order();
    final_root_boundary();
    located_encode_diagnostics();
    static_keys_and_limits();
    dynamic_keys_and_limits();
    output_capacity_and_sizes();
    validation_policy();
    direct_input_budget();
    value_traits_precedence();
    composed_sizes();
    return boost::report_errors();
}
