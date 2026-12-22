// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/detail/header.hpp>
#include <webcpp/data_formats/cbor/detail/numeric.hpp>
#include <webcpp/data_formats/cbor/detail/utf8.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstdint>
#include <limits>

namespace cbor = webcpp::data_formats::cbor;
namespace detail = cbor::detail;

namespace {

cbor::result<detail::header> read(cbor::bytes_view bytes, cbor::read_options options = {}) {
    detail::traversal_state state{};
    return detail::read_header<cbor::default_traits>(bytes, 0, options, state);
}

void exact_integer_headers_and_truncation() {
    // Scenario: exact integer headers and truncation.
    // Given literal width-boundary integer headers and their prefixes.
    // When decode their wire headers.
    // Then arguments remain exact and missing bytes report truncation.

    // Scenario: encoded integer widths preserve their full unsigned argument.
    struct fixture {
        std::array<std::uint8_t, 9> bytes;
        std::size_t size;
        std::uint64_t argument;
    };

    constexpr std::array cases{
        fixture{.bytes = {0x17}, .size = 1, .argument = 23},
        fixture{.bytes = {0x18, 0x18}, .size = 2, .argument = 24},
        fixture{.bytes = {0x18, 0xff}, .size = 2, .argument = 255},
        fixture{.bytes = {0x19, 0x01, 0x00}, .size = 3, .argument = 256},
        fixture{.bytes = {0x19, 0xff, 0xff}, .size = 3, .argument = 65535},
        fixture{.bytes = {0x1a, 0, 1, 0, 0}, .size = 5, .argument = 65536},
        fixture{.bytes = {0x1a, 0xff, 0xff, 0xff, 0xff}, .size = 5, .argument = 0xffffffffULL},
        fixture{.bytes = {0x1b, 0, 0, 0, 1, 0, 0, 0, 0}, .size = 9, .argument = 0x100000000ULL},
        fixture{
            .bytes = {0x1b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
            .size = 9,
            .argument = UINT64_MAX,
        },
    };
    for (auto const& fixture : cases) {
        const auto value = read(cbor::bytes_view(fixture.bytes).first(fixture.size));
        if (!BOOST_TEST(value.has_value())) {
            return;
        }
        BOOST_TEST(value->type == cbor::kind::unsigned_integer);
        BOOST_TEST_EQ(value->argument, fixture.argument);
        BOOST_TEST_EQ(value->payload, fixture.size);
        for (std::size_t length = 0; length < fixture.size; ++length) {
            const auto truncated = read(cbor::bytes_view(fixture.bytes).first(length));
            if (!BOOST_TEST(truncated.has_error())) {
                return;
            }
            BOOST_TEST(truncated.error().code == cbor::errc::unexpected_eof);
            BOOST_TEST_EQ(*truncated.error().offset, length);
            BOOST_TEST_EQ(*truncated.error().item_offset, 0U);
        }
    }
    constexpr auto minimum = std::to_array<std::uint8_t>({
        0x3b,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
    });
    const auto negative = read(minimum);
    if (BOOST_TEST(negative.has_value())) {
        BOOST_TEST(negative->type == cbor::kind::negative_integer);
        BOOST_TEST_EQ(negative->argument, UINT64_MAX);
    }
}

void malformed_headers_and_limits() {
    // Scenario: malformed headers and limits.
    // Given reserved headers and explicit resource limits.
    // When read the malformed or over-limit item.
    // Then the appropriate syntax or resource diagnostic is returned.

    // Scenario: reserved encodings and resource faults precede payload access.
    for (std::uint8_t major = 0; major < 8; ++major) {
        for (std::uint8_t additional = 28; additional < 31; ++additional) {
            const auto initial = static_cast<std::uint8_t>((static_cast<unsigned>(major) << 5U) |
                                                           static_cast<unsigned>(additional));
            const std::array<std::uint8_t, 1> bytes{initial};
            const auto result = read(bytes);
            if (BOOST_TEST(result.has_error())) {
                BOOST_TEST(result.error().code == cbor::errc::reserved_additional_info);
            }
        }
    }
    for (std::uint8_t value = 0; value < 32; ++value) {
        const std::array<std::uint8_t, 2> bytes{0xf8, value};
        const auto result = read(bytes);
        if (BOOST_TEST(result.has_error())) {
            BOOST_TEST(result.error().code == cbor::errc::invalid_simple_value);
        }
    }
    constexpr std::array<std::uint8_t, 1> stop{0xff};
    const auto unexpected = read(stop);
    if (BOOST_TEST(unexpected.has_error())) {
        BOOST_TEST(unexpected.error().code == cbor::errc::unexpected_break);
    }
    constexpr std::array<std::uint8_t, 3> tagged{0xc0, 0xc1, 0x01};
    const auto tags = read(tagged, {.max_tags_per_item = 1});
    if (BOOST_TEST(tags.has_error())) {
        BOOST_TEST(tags.error().code == cbor::errc::tag_limit);
        BOOST_TEST_EQ(*tags.error().item_offset, 0U);
    }
    const auto budget = read(tagged, {.max_items = 2});
    if (BOOST_TEST(budget.has_error())) {
        BOOST_TEST(budget.error().code == cbor::errc::size_limit);
    }
    const auto configuration = read({}, {.max_depth = 65});
    if (BOOST_TEST(configuration.has_error())) {
        BOOST_TEST(configuration.error().code == cbor::errc::invalid_options);
    }
    constexpr std::array<std::uint8_t, 2> large{0x58, 0xff};
    const auto size = read(large, {.max_string_bytes = 3});
    if (BOOST_TEST(size.has_error())) {
        BOOST_TEST(size.error().code == cbor::errc::size_limit);
    }
}

void all_half_payloads_are_exact() {
    // Scenario: all half payloads are exact.
    // Given every raw binary16 bit pattern.
    // When convert through the numeric helpers.
    // Then finite values, infinities, NaNs and signed zero obey exact bit rules.

    // Scenario: raw half values retain NaN payloads and signs without floating
    // conversion.
    for (std::uint32_t bits = 0; bits < 65536; ++bits) {
        const std::array<std::uint8_t, 3> bytes{
            0xf9,
            static_cast<std::uint8_t>(bits >> 8U),
            static_cast<std::uint8_t>(bits),
        };
        const auto value = read(bytes);
        if (!BOOST_TEST(value.has_value())) {
            return;
        }
        BOOST_TEST(value->type == cbor::kind::floating_point);
        const auto raw = value->floating();
        BOOST_TEST(raw.width == cbor::float_width::binary16);
        BOOST_TEST_EQ(raw.bits, bits);
    }
    // Independent IEEE binary64 expectations for widened finite and special
    // patterns.
    BOOST_TEST_EQ(detail::binary64_bits({cbor::float_width::binary16, 0x3e00}),
                  0x3ff8000000000000ULL);
    BOOST_TEST_EQ(detail::binary64_bits({cbor::float_width::binary16, 0x8000}),
                  0x8000000000000000ULL);
    BOOST_TEST_EQ(detail::binary64_bits({cbor::float_width::binary16, 0x0001}),
                  0x3e70000000000000ULL);
    BOOST_TEST_EQ(detail::binary64_bits({cbor::float_width::binary16, 0x7c01}),
                  0x7ff0040000000000ULL);
}

void utf8_state_crosses_transport_parts_but_not_chunks() {
    // Scenario: utf8 state crosses transport parts but not chunks.
    // Given valid and invalid UTF-8 sequences split across parts.
    // When feed the validator and close encoded chunks.
    // Then partial transport sequences are retained and incomplete chunks fail.

    // Scenario: a four-byte scalar can span writes, while malformed scalars fail.
    detail::utf8_state state;
    BOOST_TEST(state.push(0xf0));
    BOOST_TEST(!state.complete());
    BOOST_TEST(state.push(0x9f));
    BOOST_TEST(state.push(0x98));
    BOOST_TEST(state.push(0x80));
    BOOST_TEST(state.complete());
    constexpr std::array<std::array<std::uint8_t, 4>, 5> malformed{
        {
            {0xc0, 0x80, 0, 0},
            {0xe0, 0x80, 0x80, 0},
            {0xed, 0xa0, 0x80, 0},
            {0xf4, 0x90, 0x80, 0x80},
            {0x80, 0, 0, 0},
        },
    };
    for (auto const bytes : malformed) {
        detail::utf8_state invalid;
        bool accepted = true;
        for (auto const byte : bytes) {
            accepted = invalid.push(byte) && accepted;
        }
        BOOST_TEST(!accepted);
        BOOST_TEST(!invalid.complete());
    }
}

}  // namespace

int main() {
    exact_integer_headers_and_truncation();
    malformed_headers_and_limits();
    all_half_payloads_are_exact();
    utf8_state_crosses_transport_parts_but_not_chunks();
    return boost::report_errors();
}
