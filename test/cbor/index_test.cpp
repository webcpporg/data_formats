// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/views/index.hpp>

#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <ranges>

namespace cbor = webcpp::data_formats::cbor;
namespace views = cbor::views;

static_assert(std::ranges::view<views::indexed_array_view>);
static_assert(std::ranges::forward_range<views::indexed_array_view>);
static_assert(std::ranges::common_range<views::indexed_array_view>);
static_assert(std::ranges::borrowed_range<views::indexed_array_view>);
static_assert(std::ranges::sized_range<views::indexed_array_view>);
static_assert(std::ranges::view<views::indexed_map_view>);
static_assert(std::ranges::forward_range<views::indexed_map_view>);
static_assert(std::ranges::common_range<views::indexed_map_view>);
static_assert(std::ranges::borrowed_range<views::indexed_map_view>);
static_assert(std::ranges::sized_range<views::indexed_map_view>);

namespace {

void arrays_support_standard_search_with_explicit_numeric_projection() {
    // Scenario: arrays support standard search with explicit numeric projection.
    // Given a sorted numeric array and caller-owned records.
    // When build a checked index and apply standard range searches.
    // Then positions and projections return the expected values.

    // Scenario A11: the checked index supports ordinary forward-range algorithms.
    constexpr std::array<std::uint8_t, 4> bytes{0x83, 1, 2, 3};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto array = document->root().as_array();
    if (!BOOST_TEST(array.has_value())) {
        return;
    }
    const auto needed = views::measure_index(*array);
    if (!BOOST_TEST(needed.has_value())) {
        return;
    }
    BOOST_TEST_EQ(*needed, 3U);
    std::array<views::index_record, 3> records{};
    views::index_workspace workspace(records);
    const auto indexed = array->indexed(workspace);
    if (!BOOST_TEST(indexed.has_value())) {
        return;
    }
    BOOST_TEST_EQ(indexed->size(), 3U);
    const auto numeric = [](auto const& item) { return *item.as_uint64(); };
    auto found =
        std::ranges::find_if(*indexed, [&](auto const& item) { return numeric(item) == 2; });
    if (!BOOST_TEST(found != indexed->end())) {
        return;
    }
    BOOST_TEST_EQ(numeric(*found), 2U);
    auto const lower = std::ranges::lower_bound(*indexed, 3U, std::ranges::less{}, numeric);
    if (BOOST_TEST(lower != indexed->end())) {
        BOOST_TEST_EQ(numeric(*lower), 3U);
    }
    auto const copy = found;
    ++found;
    BOOST_TEST_EQ(numeric(*copy), 2U);
    BOOST_TEST_EQ(numeric(*found), 3U);
}

void workspace_and_invalid_text_never_publish_a_checked_view() {
    // Scenario: workspace and invalid text never publish a checked view.
    // Given too few records and malformed descendant UTF-8.
    // When attempt checked index construction.
    // Then neither failure publishes a checked range.

    // Scenario: insufficient records and invalid descendant UTF-8 fail explicitly.
    constexpr std::array<std::uint8_t, 3> bytes{0x82, 1, 2};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto array = document->root().as_array();
    if (!BOOST_TEST(array.has_value())) {
        return;
    }
    std::array<views::index_record, 1> small{};
    views::index_workspace workspace(small);
    const auto short_storage = array->indexed(workspace);
    if (BOOST_TEST(short_storage.has_error())) {
        BOOST_TEST(short_storage.error().code == cbor::errc::workspace_too_small);
    }
    constexpr std::array<std::uint8_t, 4> invalid{0x81, 0x62, 0xc0, 0x80};
    const auto text = views::read(invalid);
    if (!BOOST_TEST(text.has_value())) {
        return;
    }
    const auto text_array = text->root().as_array();
    if (!BOOST_TEST(text_array.has_value())) {
        return;
    }
    const auto rejected = text_array->indexed(workspace);
    if (BOOST_TEST(rejected.has_error())) {
        BOOST_TEST(rejected.error().code == cbor::errc::invalid_utf8);
        BOOST_TEST_EQ(*rejected.error().offset, 2U);
    }
}

void maps_expose_checked_key_value_pairs() {
    // Scenario: maps expose checked key value pairs.
    // Given a complete encoded map.
    // When index its pairs in explicit storage.
    // Then checked keys and values preserve wire order.

    constexpr std::array<std::uint8_t, 5> bytes{0xa2, 1, 10, 2, 20};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto map = document->root().as_map();
    if (!BOOST_TEST(map.has_value())) {
        return;
    }
    std::array<views::index_record, 2> records{};
    views::index_workspace workspace(records);
    const auto indexed = map->indexed(workspace);
    if (!BOOST_TEST(indexed.has_value())) {
        return;
    }
    BOOST_TEST_EQ(indexed->size(), 2U);
    auto const found = std::ranges::find_if(
        *indexed, [](auto const& entry) { return *entry.key.as_uint64() == 2; });
    if (BOOST_TEST(found != indexed->end())) {
        BOOST_TEST_EQ(*(*found).value.as_uint64(), 20U);
        BOOST_TEST_EQ((*found).key.encoded_bytes().size(), 1U);
    }
}

void indexed_positions_outlive_the_temporary_range_descriptor() {
    // Scenario: indexed positions outlive the temporary range descriptor.
    // Given persistent input/records and a temporary indexed view.
    // When retain copied iterators after the descriptor dies.
    // Then positions remain independent and valid while borrowed storage lives.

    // Scenario: input and records outlive a temporary indexed range and a large first child.
    std::array<std::uint8_t, 261> bytes{};
    bytes[0] = 0x82;
    bytes[1] = 0x59;
    bytes[2] = 0x01;
    bytes[3] = 0;
    bytes.back() = 1;
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto array = document->root().as_array();
    if (!BOOST_TEST(array.has_value())) {
        return;
    }
    std::array<views::index_record, 2> records{};
    views::index_workspace workspace(records);
    const auto checked = array->indexed(workspace);
    if (!BOOST_TEST(checked.has_value())) {
        return;
    }
    auto iterator = views::indexed_array_view(*checked).begin();
    const auto first = *iterator;
    BOOST_TEST_EQ(first.encoded_bytes().size(), 259U);
    ++iterator;
    BOOST_TEST_EQ(*(*iterator).as_uint64(), 1U);
    BOOST_TEST_EQ(first.encoded_bytes().size(), 259U);
}

}  // namespace

int main() {
    arrays_support_standard_search_with_explicit_numeric_projection();
    workspace_and_invalid_text_never_publish_a_checked_view();
    maps_expose_checked_key_value_pairs();
    indexed_positions_outlive_the_temporary_range_descriptor();
    return boost::report_errors();
}
