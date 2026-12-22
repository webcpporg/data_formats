// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <algorithm>
#include <array>
#include <boost/core/lightweight_test.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>

namespace {
namespace cbor = webcpp::data_formats::cbor;

// Given an explicit deterministic profile, floats use the shortest exact width.
void preferred_floats() {
    // Scenario: preferred floats.
    // Given floating-point values of several exact representable widths.
    // When encode under deterministic profiles.
    // Then the shortest exact representation and canonical NaN are selected.

    struct sample {
        cbor::float_bits input{};
        std::array<std::uint8_t, 9> bytes{};
        std::size_t size{};
    };

    const auto samples = std::to_array<sample>({
        {
            .input = {.width = cbor::float_width::binary64, .bits = 0x3ff0000000000000ULL},
            .bytes = {0xf9, 0x3c, 0x00},
            .size = 3,
        },
        {
            .input = {.width = cbor::float_width::binary64, .bits = 0x8000000000000000ULL},
            .bytes = {0xf9, 0x80, 0x00},
            .size = 3,
        },
        {
            .input = {.width = cbor::float_width::binary32, .bits = 0x7f800000},
            .bytes = {0xf9, 0x7c, 0x00},
            .size = 3,
        },
        {
            .input = {.width = cbor::float_width::binary64, .bits = 0xfff0000000000001ULL},
            .bytes = {0xf9, 0x7e, 0x00},
            .size = 3,
        },
        {
            .input = {.width = cbor::float_width::binary64, .bits = 0x3e70000000000000ULL},
            .bytes = {0xf9, 0x00, 0x01},
            .size = 3,
        },
        {
            .input = {.width = cbor::float_width::binary64, .bits = 0x3ff0000020000000ULL},
            .bytes = {0xfa, 0x3f, 0x80, 0x00, 0x01},
            .size = 5,
        },
        {
            .input = {.width = cbor::float_width::binary64, .bits = 0x0000000000000001ULL},
            .bytes = {0xfb, 0, 0, 0, 0, 0, 0, 0, 1},
            .size = 9,
        },
    });
    cbor::encode_options options;
    options.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    for (auto const& sample : samples) {
        std::array<std::uint8_t, 16> output{};
        cbor::bytes_encoder encoder(cbor::span_sink(output), options);
        auto const result = encoder.floating_point(sample.input);
        BOOST_TEST(result.has_value());
        if (!result) {
            continue;
        }
        BOOST_TEST(encoder.finish().has_value());
        BOOST_TEST_EQ(encoder.bytes_written(), sample.size);
        BOOST_TEST(std::equal(output.begin(), output.begin() + sample.size, sample.bytes.begin()));
    }
}

// Given nested map keys, all live previous/current key encodings require
// explicit storage.
void map_workspace() {
    // Scenario: map workspace.
    // Given maps and a bounded encoded-key arena.
    // When encode keys in valid and invalid order.
    // Then ordering is checked and storage exhaustion is explicit.

    cbor::encode_options options;
    options.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    std::array<std::uint8_t, 64> output{};
    std::array<std::uint8_t, 64> arena{};
    cbor::bytes_encoder encoder(cbor::span_sink(output), options, {arena});
    auto const opened = encoder.begin_map(2);
    BOOST_TEST(opened.has_value());
    if (!opened) {
        return;
    }
    BOOST_TEST(encoder.unsigned_integer(1).has_value());
    BOOST_TEST(encoder.null().has_value());
    BOOST_TEST(encoder.unsigned_integer(0).error().code ==
               cbor::make_error_code(cbor::errc::non_deterministic_encoding));
    BOOST_TEST(encoder.finish().error().code ==
               cbor::make_error_code(cbor::errc::non_deterministic_encoding));
    encoder.reset(cbor::span_sink(output), options, {});
    BOOST_TEST(encoder.begin_map(1).has_value());
    BOOST_TEST(encoder.unsigned_integer(0).error().code ==
               cbor::make_error_code(cbor::errc::workspace_too_small));
    encoder.reset(cbor::span_sink(output), options, {arena});
    BOOST_TEST(encoder.begin_map(2).has_value());
    BOOST_TEST(encoder.begin_map(1).has_value());
    BOOST_TEST(encoder.unsigned_integer(0).has_value());
    BOOST_TEST(encoder.unsigned_integer(0).has_value());
    BOOST_TEST(encoder.end_map().has_value());
    BOOST_TEST(encoder.null().has_value());
    BOOST_TEST(encoder.begin_map(1).has_value());
    BOOST_TEST(encoder.unsigned_integer(1).has_value());
    BOOST_TEST(encoder.unsigned_integer(0).has_value());
    BOOST_TEST(encoder.end_map().has_value());
    BOOST_TEST(encoder.null().has_value());
    BOOST_TEST(encoder.end_map().has_value());
    BOOST_TEST(encoder.finish().has_value());
    const std::array<std::uint8_t, 9> expected{0xa2, 0xa1, 0, 0, 0xf6, 0xa1, 1, 0, 0xf6};
    BOOST_TEST_EQ(encoder.bytes_written(), expected.size());
    BOOST_TEST(std::equal(expected.begin(), expected.end(), output.begin()));
    encoder.reset(cbor::span_sink(output), options, {arena});
    BOOST_TEST(encoder.begin_array(cbor::indefinite).error().code ==
               cbor::make_error_code(cbor::errc::non_deterministic_encoding));
    BOOST_TEST_EQ(encoder.bytes_written(), 0U);
}

// Given core and length-first order, integer 24 and -1 have opposite ordering.
void distinct_orders() {
    // Scenario: distinct orders.
    // Given keys whose lexical and length-first ordering differ.
    // When encode under each named deterministic profile.
    // Then each profile accepts only its specified order.

    for (auto const profile : {
             cbor::encoding_profile::rfc8949_core_deterministic,
             cbor::encoding_profile::rfc8949_length_first,
         }) {
        std::array<std::uint8_t, 32> output{};
        std::array<std::uint8_t, 32> arena{};
        cbor::encode_options options;
        options.profile = profile;
        cbor::bytes_encoder encoder(cbor::span_sink(output), options, {arena});
        auto const opened = encoder.begin_map(2);
        BOOST_TEST(opened.has_value());
        if (!opened) {
            continue;
        }
        if (profile == cbor::encoding_profile::rfc8949_core_deterministic) {
            BOOST_TEST(encoder.unsigned_integer(24).has_value());
            BOOST_TEST(encoder.null().has_value());
            BOOST_TEST(encoder.negative_integer(0).has_value());
        } else {
            BOOST_TEST(encoder.negative_integer(0).has_value());
            BOOST_TEST(encoder.null().has_value());
            BOOST_TEST(encoder.unsigned_integer(24).has_value());
        }
        BOOST_TEST(encoder.null().has_value());
        BOOST_TEST(encoder.end_map().has_value());
        BOOST_TEST(encoder.finish().has_value());
    }
}

// Given independent wire bytes, deterministic validation rejects nonpreferred
// representations.
void validation() {
    // Scenario: validation.
    // Given preferred and nonpreferred literal encodings.
    // When validate with an explicit profile.
    // Then nonpreferred forms fail only when that policy is selected.

    cbor::validation_options checks;
    checks.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    const std::array<std::uint8_t, 6> good{0xa2, 0x18, 0x18, 0xf6, 0x20, 0xf6};
    auto const valid = cbor::views::validate(good, cbor::read_options(), checks);
    BOOST_TEST(valid.has_value());
    const std::array<std::uint8_t, 2> wide{0x18, 0x01};
    const std::array<std::uint8_t, 4> tagged{0xd8, 0x00, 0x61, 0x61};
    const std::array<std::uint8_t, 3> nan{0xf9, 0xfe, 0x01};
    const std::array<std::uint8_t, 5> duplicate{0xa2, 0, 0, 0, 0};
    const std::array<std::uint8_t, 2> indefinite{0x9f, 0xff};
    const auto failures =
        std::to_array<cbor::bytes_view>({wide, tagged, nan, duplicate, indefinite});
    for (auto const input : failures) {
        auto const result = cbor::views::validate(input, cbor::read_options(), checks);
        BOOST_TEST(!result);
        if (!result) {
            BOOST_TEST(result.error().code ==
                       cbor::make_error_code(cbor::errc::non_deterministic_encoding));
        }
    }
    checks.profile = cbor::encoding_profile::rfc8949_length_first;
    auto const wrong_order = cbor::views::validate(good, cbor::read_options(), checks);
    BOOST_TEST(!wrong_order);
    if (!wrong_order) {
        BOOST_TEST(wrong_order.error().code ==
                   cbor::make_error_code(cbor::errc::non_deterministic_encoding));
    }
}

// Given every binary16 input, deterministic mode changes only the selected NaN
// representation.
void all_half_patterns() {
    // Scenario: all half patterns.
    // Given every binary16 bit pattern.
    // When apply preferred encoding and validation.
    // Then finite exact values and canonical NaN follow deterministic rules.

    cbor::encode_options options;
    options.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    std::array<std::uint8_t, 3> output{};
    cbor::bytes_encoder encoder(cbor::span_sink(output), options);
    for (std::uint32_t bits = 0; bits != 65536; ++bits) {
        encoder.reset(cbor::span_sink(output));
        const auto result =
            encoder.floating_point({.width = cbor::float_width::binary16, .bits = bits});
        BOOST_TEST(result.has_value());
        if (!result) {
            return;
        }
        const bool nan = (bits & 0x7c00U) == 0x7c00U && (bits & 0x3ffU) != 0;
        const auto expected = nan ? 0x7e00U : bits;
        BOOST_TEST_EQ(encoder.bytes_written(), 3U);
        BOOST_TEST_EQ(output[0], 0xf9);
        BOOST_TEST_EQ(output[1], expected >> 8U);
        BOOST_TEST_EQ(output[2], expected & 0xffU);
    }
}

// Given a four-byte arena, an ancestor key and nested key cannot silently share
// storage.
void simultaneous_capacity() {
    // Scenario: simultaneous capacity.
    // Given nested map keys sharing caller storage.
    // When encode with varying arena capacities.
    // Then all live key intervals are counted and reclaimed safely.

    cbor::encode_options options;
    options.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    std::array<std::uint8_t, 32> output{};
    std::array<std::uint8_t, 4> arena{};
    cbor::bytes_encoder encoder(cbor::span_sink(output), options, {arena});
    BOOST_TEST(encoder.begin_map(1).has_value());
    BOOST_TEST(encoder.begin_map(2).has_value());
    BOOST_TEST(encoder.unsigned_integer(0).has_value());
    BOOST_TEST(encoder.null().has_value());
    const auto exhausted = encoder.unsigned_integer(1);
    BOOST_TEST(!exhausted);
    if (!exhausted) {
        BOOST_TEST(exhausted.error().code ==
                   cbor::make_error_code(cbor::errc::workspace_too_small));
    }
    // When a completed map releases its previous key, a sibling can reuse the
    // same bytes.
    encoder.reset(cbor::span_sink(output), options, {arena});
    BOOST_TEST(encoder.begin_array(2).has_value());
    for (unsigned i = 0; i < 2; ++i) {
        BOOST_TEST(encoder.begin_map(1).has_value());
        BOOST_TEST(encoder.unsigned_integer(256).has_value());
        BOOST_TEST(encoder.null().has_value());
        BOOST_TEST(encoder.end_map().has_value());
    }
    BOOST_TEST(encoder.end_array().has_value());
    BOOST_TEST(encoder.finish().has_value());
    // An empty map consumes no key arena, even in deterministic mode.
    encoder.reset(cbor::span_sink(output), options, {});
    BOOST_TEST(encoder.begin_map(0).has_value());
    BOOST_TEST(encoder.end_map().has_value());
    BOOST_TEST(encoder.finish().has_value());
}

}  // namespace

int main() {
    all_half_patterns();
    simultaneous_capacity();
    preferred_floats();
    map_workspace();
    distinct_orders();
    validation();
    return boost::report_errors();
}
