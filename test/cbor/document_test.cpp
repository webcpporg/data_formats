// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <vector>
#include <webcpp/data_formats/cbor/adapters/diagnostics.hpp>
#include <webcpp/data_formats/cbor/adapters/document.hpp>
#include <webcpp/data_formats/cbor/config.hpp>

namespace {
namespace cbor = webcpp::data_formats::cbor;
namespace codecs = webcpp::codecs;
namespace doc = webcpp::document;
using document = doc::basic_document<>;
static_assert(!cbor::value_readable<doc::basic_document<doc::default_traits, doc::external>,
                                    cbor::basic_value_reader<>, cbor::empty_context>);
static_assert(!cbor::value_readable<document, cbor::basic_value_reader<>,
                                    cbor::adapters::document_context<doc::js_traits>>);

// Decimal coefficients beyond binary64 precision retain every significant
// digit.
void decimals() {
    // Scenario: decimals.
    // Given literal decimal fractions and large integer coefficients.
    // When decode through the default exact document mapping.
    // Then coefficient/exponent values stay exact and out-of-range values fail.

    const std::vector<std::uint8_t> wire{
        0xc4, 0x82, 0x23, 0xc2, 0x4e, 0x3c, 0xde, 0x6f, 0xff, 0x97,
        0x32, 0xde, 0x82, 0x5c, 0xd0, 0x7e, 0x96, 0xaf, 0xf2,
    };
    auto decoded = codecs::decode<document>(cbor::format(), wire);
    BOOST_TEST(decoded.has_value());
    if (!decoded) {
        return;
    }
    auto actual = decoded->root().get<doc::default_traits::number>();
    auto expected = doc::number_codec<doc::default_traits::number>::parse(
        "123456789012345678901234567890.1234");
    BOOST_TEST(actual.has_value() && expected.has_value());
    if (actual && expected) {
        BOOST_TEST(*actual == *expected);
    }
    auto encoded = codecs::encode(cbor::format(), *decoded);
    BOOST_TEST(encoded.has_value());
    if (encoded) {
        BOOST_TEST(*encoded == wire);
    }
    auto handle_encoded = codecs::encode(cbor::format(), decoded->root());
    BOOST_TEST(handle_encoded.has_value());
    if (handle_encoded) {
        BOOST_TEST(*handle_encoded == wire);
    }

    const std::vector<std::uint8_t> too_precise{
        0xc4, 0x82, 0x00, 0xc2, 0x4f, 0x01, 0xed, 0x09, 0xbe, 0xad,
        0x87, 0xc0, 0x37, 0x8d, 0x8e, 0x64, 0,    0,    0,    1,
    };
    auto const rejected = codecs::decode<document>(cbor::format(), too_precise);
    BOOST_TEST(!rejected);
    if (!rejected) {
        BOOST_TEST(rejected.error() == cbor::make_error_code(cbor::errc::number_out_of_range));
    }
    // A large coefficient alone is not a range error: the exact scaled value is
    // one.
    const std::vector<std::uint8_t> scaled{
        0xc4, 0x82, 0x38, 0x27, 0xc2, 0x51, 0x1d, 0x63, 0x29, 0xf1, 0xc3, 0x5c,
        0xa4, 0xbf, 0xab, 0xb9, 0xf5, 0x61, 0,    0,    0,    0,    0,
    };
    auto one = codecs::decode<document>(cbor::format(), scaled);
    BOOST_TEST(one.has_value());
    if (one) {
        BOOST_TEST(one->root().get<std::int64_t>() == 1);
    }
}

// The destination receives native bytes and independently allocated nested
// values.
void structured() {
    // Scenario: structured.
    // Given structured CBOR containing text and native bytes.
    // When materialize and encode a document.
    // Then structured fields and binary values retain their representation.

    const std::vector<std::uint8_t> wire{
        0xa2, 0x61, 'b', 0x43, 0, 0xff, 1, 0x61, 'a', 0x82, 0xf5, 0xf6,
    };
    auto decoded = codecs::decode<document>(cbor::format(), wire);
    BOOST_TEST(decoded.has_value());
    if (!decoded) {
        return;
    }
    auto bytes = decoded->root()["b"].get<std::span<const std::byte>>();
    BOOST_TEST(bytes.has_value());
    if (bytes) {
        BOOST_TEST_EQ(bytes->size(), 3U);
        BOOST_TEST((*bytes)[1] == std::byte{0xff});
    }
    BOOST_TEST(decoded->root()["a"][std::uint64_t{0}].get<bool>() == true);
    BOOST_TEST(decoded->root()["a"][std::uint64_t{1}].is_null());
    std::optional<cbor::diagnostic> failure;
    auto encoded =
        codecs::encode(cbor::adapters::with_diagnostics(cbor::format(), failure), *decoded);
    if (!encoded && failure) {
        std::cerr << "structured encode: " << failure->code.message() << " path";
        for (std::size_t i = 0; i < failure->path_size; ++i) {
            std::cerr << " " << static_cast<int>(failure->path[i].kind) << ":"
                      << failure->path[i].index;
        }
        std::cerr << "\n";
    }
    BOOST_TEST(encoded.has_value());
    if (encoded) {
        BOOST_TEST(*encoded == wire);
    }
    for (auto const& invalid : std::vector<std::vector<std::uint8_t>>{
             {0xa1, 1, 0},
             {0xa2, 0x61, 'x', 0, 0x61, 'x', 1},
             {0xf7},
             {0xf0},
             {0xd8, 0x64, 0},
         }) {
        BOOST_TEST(!codecs::decode<document>(cbor::format(), invalid));
    }
}

// Fragment concatenation and an external image use only their explicit
// workspaces.
void external_and_fragments() {
    // Scenario: external and fragments.
    // Given external document backing and fragmented strings.
    // When decode with explicit capacities and scratch spans.
    // Then sufficient storage succeeds and shortages publish no result.

    using external_document = doc::basic_document<doc::default_traits, doc::external>;
    cbor::adapters::document_context<doc::default_traits, doc::external> context;
    alignas(16) std::array<std::byte, 8192> backing{};
    std::array<std::uint8_t, 32> scratch{};
    context.backing = backing;
    context.string_workspace = scratch;
    const std::vector<std::uint8_t> wire{
        0xa1, 0x7f, 0x61, 'a', 0x61, 'b', 0xff, 0x5f, 0x41, 1, 0x42, 2, 3, 0xff,
    };
    auto decoded = codecs::decode<external_document>(
        cbor::adapters::with_context(cbor::format(), context), wire);
    BOOST_TEST(decoded.has_value());
    if (decoded) {
        auto bytes = decoded->root()["ab"].get<std::span<const std::byte>>();
        BOOST_TEST(bytes.has_value());
        if (bytes) {
            BOOST_TEST_EQ(bytes->size(), 3U);
        }
    }
    context.backing = std::span<std::byte>(backing).first(64);
    auto const small = codecs::decode<external_document>(
        cbor::adapters::with_context(cbor::format(), context), wire);
    BOOST_TEST(!small);
    if (!small) {
        BOOST_TEST(small.error() == cbor::make_error_code(cbor::errc::output_too_small));
    }
    context.backing = backing;
    context.string_workspace = {};
    auto const missing = codecs::decode<external_document>(
        cbor::adapters::with_context(cbor::format(), context), wire);
    BOOST_TEST(!missing);
    if (!missing) {
        BOOST_TEST(missing.error() == cbor::make_error_code(cbor::errc::workspace_too_small));
    }
}

// Binary floats are admitted only when the configured numeric representation is
// exact.
void binary_numbers() {
    // Scenario: binary numbers.
    // Given binary fractions and JS precision boundaries.
    // When decode using decimal and JS numeric traits.
    // Then only exactly representable selected-domain values succeed.

    const std::array<std::uint8_t, 3> half{0xf9, 0x38, 0};
    auto decoded = codecs::decode<document>(cbor::format(), half);
    BOOST_TEST(decoded.has_value());
    if (decoded) {
        auto n = decoded->root().get<doc::default_traits::number>();
        BOOST_TEST(n.has_value());
        if (n) {
            BOOST_TEST(*n == doc::default_traits::number(5, -1));
        }
    }
    const auto binary_tenth = std::to_array<std::uint8_t>({
        0xfb,
        0x3f,
        0xb9,
        0x99,
        0x99,
        0x99,
        0x99,
        0x99,
        0x9a,
    });
    BOOST_TEST(!codecs::decode<document>(cbor::format(), binary_tenth));
    using js_document = doc::basic_document<doc::js_traits>;
    const std::array<std::uint8_t, 4> decimal_tenth{0xc4, 0x82, 0x20, 1};
    BOOST_TEST(!codecs::decode<js_document>(cbor::format(), decimal_tenth));
    const std::array<std::uint8_t, 9> unsafe_integer{0x1b, 0, 0x20, 0, 0, 0, 0, 0, 1};
    BOOST_TEST(!codecs::decode<js_document>(cbor::format(), unsafe_integer));
    const std::array<std::uint8_t, 5> utf8{0x64, 0xf0, 0x9f, 0x98, 0x80};
    auto text = codecs::decode<js_document>(cbor::format(), utf8);
    BOOST_TEST(text.has_value());
    if (text) {
        auto units = text->root().get<std::u16string_view>();
        BOOST_TEST(units.has_value());
        if (units) {
            BOOST_TEST(*units == u"\U0001f600");
        }
        auto encoded = codecs::encode(cbor::format(), *text);
        BOOST_TEST(encoded.has_value());
        if (encoded) {
            BOOST_TEST(std::equal(encoded->begin(), encoded->end(), utf8.begin(), utf8.end()));
        }
    }
}

// Date mappings are opt-in and never hide millisecond loss or a tag-4 value
// inside tag 1.
void dates() {
    // Scenario: dates.
    // Given date values and explicit tag-0/tag-1 mapping policies.
    // When encode and decode millisecond dates.
    // Then disabled, lossy and invalid dates fail while exact dates survive.

    auto made = document::create();
    BOOST_TEST(made.has_value());
    if (!made) {
        return;
    }
    BOOST_TEST(made->root().set(doc::date_ms{std::chrono::milliseconds{125}}).has_value());
    BOOST_TEST(!codecs::encode(cbor::format(), *made));
    cbor::adapters::document_context<> context;
    context.dates = cbor::adapters::date_mapping::utc_rfc3339;
    auto fmt = cbor::adapters::with_context(cbor::format(), context);
    const std::vector<std::uint8_t> text{
        0xc0, 0x78, 0x18, '1', '9', '7', '0', '-', '0', '1', '-', '0', '1', 'T',
        '0',  '0',  ':',  '0', '0', ':', '0', '0', '.', '1', '2', '5', 'Z',
    };
    auto encoded = codecs::encode(fmt, *made);
    BOOST_TEST(encoded.has_value());
    if (encoded) {
        BOOST_TEST(*encoded == text);
    }
    auto decoded = codecs::decode<document>(fmt, text);
    BOOST_TEST(decoded.has_value());
    if (decoded) {
        auto date = decoded->root().get<doc::date_ms>();
        BOOST_TEST(date.has_value());
        if (date) {
            BOOST_TEST_EQ(date->time_since_epoch().count(), 125);
        }
    }
    BOOST_TEST(!codecs::decode<document>(cbor::format(), text));
    context.dates = cbor::adapters::date_mapping::epoch_seconds_exact;
    fmt = cbor::adapters::with_context(cbor::format(), context);
    auto epoch = codecs::encode(fmt, *made);
    BOOST_TEST(epoch.has_value());
    const std::vector<std::uint8_t> expected{0xc1, 0xfb, 0x3f, 0xc0, 0, 0, 0, 0, 0, 0};
    if (epoch) {
        BOOST_TEST(*epoch == expected);
    }
    auto back = codecs::decode<document>(fmt, expected);
    BOOST_TEST(back.has_value());
    if (back) {
        auto date = back->root().get<doc::date_ms>();
        BOOST_TEST(date.has_value());
        if (date) {
            BOOST_TEST_EQ(date->time_since_epoch().count(), 125);
        }
    }
    BOOST_TEST(made->root().set(doc::date_ms{std::chrono::milliseconds{1}}).has_value());
    BOOST_TEST(!codecs::encode(fmt, *made));
    const std::vector<std::uint8_t> lost{
        0xc1,
        0xf9,
        0x14,
        0,
    };  // 2^-10 seconds, not whole milliseconds.
    BOOST_TEST(!codecs::decode<document>(fmt, lost));
    const std::vector<std::uint8_t> nested_decimal{0xc1, 0xc4, 0x82, 0x22, 1};
    BOOST_TEST(!codecs::decode<document>(fmt, nested_decimal));
}

// Explicit deterministic order records remain independent across nested maps.
void deterministic_document() {
    // Scenario: deterministic document.
    // Given a document with unordered nested objects.
    // When encode using caller ordering storage and a deterministic profile.
    // Then keys are ordered without modifying the document.

    auto made = document::create();
    BOOST_TEST(made.has_value());
    if (!made) {
        return;
    }
    BOOST_TEST(made->root().set(doc::object{}).has_value());
    BOOST_TEST(made->root()["z"].set(doc::object{}).has_value());
    BOOST_TEST(made->root()["z"]["b"].set(1).has_value());
    BOOST_TEST(made->root()["z"]["a"].set(2).has_value());
    BOOST_TEST(made->root()["a"].set(0).has_value());
    cbor::format base;
    base.encoding.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    std::array<std::uint8_t, 32> keys{};
    std::array<cbor::adapters::document_order_entry<doc::default_traits, doc::owned>, 4> order{};
    base.workspace = {keys};
    cbor::adapters::document_context<> context;
    context.map_order = order;
    auto encoded = codecs::encode(cbor::adapters::with_context(base, context), *made);
    const std::vector<std::uint8_t> expected{
        0xa2, 0x61, 'a', 0, 0x61, 'z', 0xa2, 0x61, 'a', 2, 0x61, 'b', 1,
    };
    BOOST_TEST(encoded.has_value());
    if (encoded) {
        BOOST_TEST(*encoded == expected);
    }
    context.map_order = std::span(order).first(3);
    BOOST_TEST(!codecs::encode(cbor::adapters::with_context(base, context), *made));
}

// Exact negative native arguments extend below int64 without becoming rounded
// decimals.
void full_negative_argument() {
    // Scenario: full negative argument.
    // Given the full negative CBOR argument representing minus two to the
    // sixty-fourth. When decode and re-encode with prefer_integer. Then the exact
    // value remains a native negative integer.

    const std::vector<std::uint8_t> wire{0x3b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    auto decoded = codecs::decode<document>(cbor::format(), wire);
    BOOST_TEST(decoded.has_value());
    if (!decoded) {
        return;
    }
    auto value = decoded->root().get<doc::default_traits::number>();
    auto expected = doc::number_codec<doc::default_traits::number>::parse("-18446744073709551616");
    BOOST_TEST(value.has_value() && expected.has_value());
    if (value && expected) {
        BOOST_TEST(*value == *expected);
    }
    auto encoded = codecs::encode(cbor::format(), *decoded);
    BOOST_TEST(encoded.has_value());
    if (encoded) {
        BOOST_TEST(*encoded == wire);
    }
}

// UTC normalization accepts exact offsets but rejects leap seconds, precision
// loss and year overflow.
void date_boundaries() {
    // Scenario: date boundaries.
    // Given boundary UTC years, offsets and fractional milliseconds.
    // When apply explicit date mappings.
    // Then range and precision checks reject values outside the date contract.

    cbor::adapters::document_context<> context;
    context.dates = cbor::adapters::date_mapping::utc_rfc3339;
    auto const fmt = cbor::adapters::with_context(cbor::format(), context);
    const auto wire = [](std::string_view text) {
        std::vector<std::uint8_t> bytes{0xc0, 0x78, static_cast<std::uint8_t>(text.size())};
        bytes.insert(bytes.end(), text.begin(), text.end());
        return bytes;
    };
    auto normalized = codecs::decode<document>(fmt, wire("1970-01-01T01:00:00.125+01:00"));
    BOOST_TEST(normalized.has_value());
    if (normalized) {
        auto value = normalized->root().get<doc::date_ms>();
        BOOST_TEST(value.has_value());
        if (value) {
            BOOST_TEST_EQ(value->time_since_epoch().count(), 125);
        }
    }
    for (std::string_view const text : {
             "2016-12-31T23:59:60.000Z",
             "1970-01-01T00:00:00.0001Z",
             "0000-01-01T00:00:00.000+01:00",
             "2023-02-29T00:00:00.000Z",
         }) {
        BOOST_TEST(!codecs::decode<document>(fmt, wire(text)));
    }
    auto made = document::create();
    BOOST_TEST(made.has_value());
    if (!made) {
        return;
    }
    const auto outside = std::chrono::sys_days{std::chrono::year{10000} / std::chrono::January / 1};
    BOOST_TEST(made->root()
                   .set(doc::date_ms{std::chrono::duration_cast<std::chrono::milliseconds>(
                       outside.time_since_epoch())})
                   .has_value());
    BOOST_TEST(!codecs::encode(fmt, *made));
    context.dates = cbor::adapters::date_mapping::epoch_seconds_exact;
    auto const epoch = cbor::adapters::with_context(cbor::format(), context);
    const std::vector<std::uint8_t> negative{0xc1, 0xfb, 0xbf, 0xc0, 0, 0, 0, 0, 0, 0};
    auto decoded = codecs::decode<document>(epoch, negative);
    BOOST_TEST(decoded.has_value());
    if (decoded) {
        auto value = decoded->root().get<doc::date_ms>();
        BOOST_TEST(value.has_value());
        if (value) {
            BOOST_TEST_EQ(value->time_since_epoch().count(), -125);
        }
    }
}

// Extreme epoch dates must be rejected before narrowing to the standard day representation.
void extreme_dates_do_not_wrap_into_supported_years() {
    // Given valid document dates whose epoch milliseconds exceed the four-digit-year domain.
    // When encoding through the public UTC date mapping.
    // Then positive and negative wraparound values report number_out_of_range.
    auto made = document::create();
    if (!BOOST_TEST(made.has_value())) {
        return;
    }
    cbor::adapters::document_context<> context;
    context.dates = cbor::adapters::date_mapping::utc_rfc3339;
    auto const fmt = cbor::adapters::with_context(cbor::format(), context);
    constexpr auto values = std::to_array<std::int64_t>({
        8'640'000'000'000'000LL,
        -8'640'000'000'000'000LL,
    });
    for (auto const milliseconds : values) {
        const auto assigned =
            made->root().set(doc::date_ms{std::chrono::milliseconds{milliseconds}});
        if (!BOOST_TEST(assigned.has_value())) {
            return;
        }
        const auto encoded = codecs::encode(fmt, *made);
        if (BOOST_TEST(encoded.has_error())) {
            BOOST_TEST(encoded.error() == cbor::make_error_code(cbor::errc::number_out_of_range));
        }
    }
    // The document itself rejects larger epochs, but the internal formatter must
    // still check its int64 input before narrowing to a library-defined days::rep.
    constexpr auto wrapped = std::int64_t{4294967296} * 86400000;
    for (auto const milliseconds : std::to_array<std::int64_t>({
             wrapped,
             -wrapped,
             INT64_MAX,
             INT64_MIN,
         })) {
        BOOST_TEST(!cbor::detail::document_date_text(milliseconds));
    }
}

}  // namespace

int main() {
    extreme_dates_do_not_wrap_into_supported_years();
    deterministic_document();
    full_negative_argument();
    date_boundaries();
    decimals();
    structured();
    external_and_fragments();
    binary_numbers();
    dates();
    return boost::report_errors();
}
