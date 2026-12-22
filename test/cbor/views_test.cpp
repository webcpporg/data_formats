// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/validate.hpp>
#include <webcpp/data_formats/cbor/view.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstdint>
#include <limits>

namespace cbor = webcpp::data_formats::cbor;
namespace views = cbor::views;

namespace {

void lazy_headers_do_not_claim_complete_validation() {
    // Scenario: lazy headers do not claim complete validation.
    // Given a readable outer header with malformed unread descendants.
    // When create a lazy root and then validate completely.
    // Then initial success does not hide the deferred failure.

    // Scenario A01: a root header succeeds before a truncated third element is
    // visited.
    constexpr std::array<std::uint8_t, 4> bytes{0x83, 1, 2, 0x18};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    BOOST_TEST(document->root().type() == cbor::kind::array);
    const auto checked = document->validate();
    if (BOOST_TEST(checked.has_error())) {
        BOOST_TEST(checked.error().code == cbor::errc::unexpected_eof);
        BOOST_TEST_EQ(*checked.error().offset, 4U);
        BOOST_TEST_EQ(*checked.error().item_offset, 3U);
        BOOST_TEST_EQ(checked.error().path_size, 1U);
        BOOST_TEST_EQ(checked.error().path[0].index, 2U);
    }
    // Scenario A02: a nested incomplete header has the original physical
    // location.
    constexpr std::array<std::uint8_t, 3> nested{0x82, 0x81, 0x18};
    const auto root = views::read(nested);
    if (!BOOST_TEST(root.has_value())) {
        return;
    }
    const auto nested_error = root->validate();
    if (BOOST_TEST(nested_error.has_error())) {
        BOOST_TEST_EQ(*nested_error.error().offset, 3U);
        BOOST_TEST_EQ(*nested_error.error().item_offset, 2U);
        BOOST_TEST_EQ(nested_error.error().path_size, 2U);
    }
}

void single_root_framing_and_checked_extents() {
    // Scenario: single root framing and checked extents.
    // Given a complete root followed by additional bytes.
    // When request single-root and prefix extents.
    // Then framing and consumed extents follow the selected operation.

    // Scenario A04: recognizing one root does not consume trailing data.
    constexpr std::array<std::uint8_t, 2> bytes{1, 2};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto value = document->root().as_uint64();
    if (BOOST_TEST(value.has_value())) {
        BOOST_TEST_EQ(*value, 1U);
    }
    BOOST_TEST(document->root().validate().has_value());
    const auto whole = document->validate();
    if (BOOST_TEST(whole.has_error())) {
        BOOST_TEST(whole.error().code == cbor::errc::trailing_data);
        BOOST_TEST_EQ(*whole.error().offset, 1U);
    }
    constexpr std::array<std::uint8_t, 5> nested{0x82, 0x01, 0x81, 0x18, 0x18};
    const auto checked = views::read_item(nested);
    if (BOOST_TEST(checked.has_value())) {
        BOOST_TEST_EQ(checked->encoded_bytes().size(), nested.size());
    }
    const auto empty = views::read(cbor::bytes_view{});
    if (BOOST_TEST(empty.has_error())) {
        BOOST_TEST(empty.error().code == cbor::errc::unexpected_eof);
        BOOST_TEST_EQ(*empty.error().offset, 0U);
    }
}

void types_and_full_width_numbers_are_exact() {
    // Scenario: types and full width numbers are exact.
    // Given all supported scalar kinds and full-width integers.
    // When request matching and incompatible scalar accessors.
    // Then exact values survive and incompatible conversions fail.

    // Scenario A13: integer access never narrows the -2^64 representation.
    constexpr auto bytes = std::to_array<std::uint8_t>({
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
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto integer = document->root().as_integer();
    if (BOOST_TEST(integer.has_value())) {
        BOOST_TEST(integer->negative);
        BOOST_TEST_EQ(integer->argument, UINT64_MAX);
    }
    const auto narrow = document->root().as_int64();
    if (BOOST_TEST(narrow.has_error())) {
        BOOST_TEST(narrow.error().code == cbor::errc::number_out_of_range);
    }
    const auto float_conversion = document->root().as_double();
    if (BOOST_TEST(float_conversion.has_error())) {
        BOOST_TEST(float_conversion.error().code == cbor::errc::type_mismatch);
    }
    constexpr std::array<std::uint8_t, 4> tagged{0xd8, 0x64, 0xc1, 0x01};
    const auto tags = views::read(tagged);
    if (!BOOST_TEST(tags.has_value())) {
        return;
    }
    std::array<std::uint64_t, 2> observed{};
    std::size_t count = 0;
    for (auto const tag : tags->root().tags()) {
        if (count < observed.size()) {
            observed[count] = tag;
        }
        ++count;
    }
    BOOST_TEST_EQ(count, 2U);
    BOOST_TEST_EQ(observed[0], 100U);
    BOOST_TEST_EQ(observed[1], 1U);
}

void inherited_limits_and_truncated_paths() {
    // Scenario: inherited limits and truncated paths.
    // Given nested items and constrained depth/path capacity.
    // When traverse with inherited limits.
    // Then resource errors retain bounded paths and explicit truncation.

    // Scenario A10: limits are enforced without recursion or proportional
    // allocation.
    constexpr std::array<std::uint8_t, 1> scalar{0x00};
    BOOST_TEST(views::read(scalar, {.max_depth = 0}).has_value());
    constexpr std::array<std::uint8_t, 1> empty_array{0x80};
    const auto forbidden = views::read(empty_array, {.max_depth = 0});
    if (BOOST_TEST(forbidden.has_error())) {
        BOOST_TEST(forbidden.error().code == cbor::errc::depth_limit);
    }
    std::array<std::uint8_t, 19> deep{};
    deep.fill(0x81);
    deep.back() = 0x18;
    const auto document = views::read(deep);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto checked = document->validate();
    if (BOOST_TEST(checked.has_error())) {
        BOOST_TEST(checked.error().code == cbor::errc::unexpected_eof);
        BOOST_TEST_EQ(checked.error().path_size, 16U);
        BOOST_TEST(checked.error().path_truncated);
        BOOST_TEST_EQ(*checked.error().item_offset, 18U);
    }
    const auto bounded = views::read(deep, {.max_depth = 2});
    if (!BOOST_TEST(bounded.has_value())) {
        return;
    }
    const auto depth = bounded->validate();
    if (BOOST_TEST(depth.has_error())) {
        BOOST_TEST(depth.error().code == cbor::errc::depth_limit);
    }
}

void structural_extent_is_separate_from_text_validity() {
    // Scenario: structural extent is separate from text validity.
    // Given a structurally delimited string containing invalid UTF-8.
    // When measure extent and request complete validation.
    // Then structural success does not claim valid text.

    // Scenario: encoded bytes remain accessible when text validity fails.
    constexpr std::array<std::uint8_t, 3> text{0x62, 0xc0, 0x80};
    const auto document = views::read(text);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto encoding = document->root().encoded_bytes();
    if (BOOST_TEST(encoding.has_value())) {
        BOOST_TEST_EQ(encoding->size(), 3U);
    }
    const auto checked = document->validate();
    if (BOOST_TEST(checked.has_error())) {
        BOOST_TEST(checked.error().code == cbor::errc::invalid_utf8);
        BOOST_TEST_EQ(*checked.error().offset, 1U);
    }
    BOOST_TEST(document->validate({.utf8 = false}).has_value());
}

}  // namespace

int main() {
    lazy_headers_do_not_claim_complete_validation();
    single_root_framing_and_checked_extents();
    types_and_full_width_numbers_are_exact();
    inherited_limits_and_truncated_paths();
    structural_extent_is_separate_from_text_validity();
    return boost::report_errors();
}
