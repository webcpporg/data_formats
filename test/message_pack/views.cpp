// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Views: indexes over fixtures, exact encoded intervals, payloads, typed
// accessors, ranges, lookups by any key, PMR and fixed record storage, and
// budgets.

#include "support/bookkeeping.hpp"
#include "support/common.hpp"

#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <ranges>
#include <string>
#include <vector>

namespace {

using namespace test;
namespace views = mp::views;

// Every descendant's interval is the exact subrange of the input that
// re-indexes to the same subtree.
void intervals(mp::byte_view input) {
    auto doc = views::parse_view(input);
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    auto const root = doc->root();
    BOOST_TEST(root.encoded_bytes().data() == input.data());
    BOOST_TEST_EQ(root.encoded_size(), input.size());
    for (auto v : views::descendants(root)) {
        auto const encoded = v.encoded_bytes();
        BOOST_TEST(encoded.data() == input.data() + v.offset());
        BOOST_TEST(v.offset() + v.encoded_size() <= input.size());
        auto const alone = views::parse_view(encoded);
        if (!BOOST_TEST(alone.has_value())) {
            continue;
        }
        BOOST_TEST_EQ(values(encoded), [&] {
            collector c{false};
            walk(v, mp::position::root, 0, c);
            return joined(c.events);
        }());
    }
}

void fixtures() {
    for (const auto* text : {
             "81 a1 61 2a",
             "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a",
             "81 a1 61 92 01 81 a1 62 c0",
             "82 91 c0 81 01 02 c4 02 aa bb 93 90 80 a0",
             "dc 00 02 de 00 01 c3 c2 da 00 02 c2 80",
             "c0",
             "90",
             "c7 0c ff 1d cd 65 00 ff ff ff ff ff ff ff ff",
         }) {
        auto const input = hex(text);
        auto const view = by_view(input);
        BOOST_TEST(!view.ec);
        BOOST_TEST(agree(view, by_cursor(input)));
        intervals(input);
    }
    // One record per value, keys included.
    auto const input = hex("82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a");
    auto doc = views::parse_view(input);
    BOOST_TEST_EQ(doc->record_count(), 5u);
    BOOST_TEST(doc->input().data() == input.data());
}

void navigation() {
    // {"a":[1,{"b":nil}], 7:"x", [1]:{}}
    auto const input = hex("83 a1 61 92 01 81 a1 62 c0 07 a1 78 91 01 80");
    auto doc = views::parse_view(input);
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    auto const root = doc->root();
    BOOST_TEST(root.is_map());
    BOOST_TEST_EQ(root.size(), 3u);
    auto const a = root.at("a");
    if (!BOOST_TEST(a.has_value())) {
        return;
    }
    BOOST_TEST(a->is_array());
    BOOST_TEST_EQ(a->offset(), 3u);
    BOOST_TEST_EQ(hex_of(a->encoded_bytes()), "920181a162c0");
    auto const inner = a->at(1);
    BOOST_TEST(inner->is_map());
    auto const b = inner->at("b");
    BOOST_TEST(b->is_nil());
    BOOST_TEST_EQ(b->offset(), 8u);
    BOOST_TEST(a->at(2).error() == mp::errc::index_out_of_range);
    BOOST_TEST(root.at("zz").error() == mp::errc::key_not_found);
    BOOST_TEST(root.at(0).error() == mp::errc::type_mismatch);
    BOOST_TEST(a->at("a").error() == mp::errc::type_mismatch);
    // Keys of any kind: an integer key is not a str key.
    auto const map = root.as_map();
    BOOST_TEST(map->find("7") == map->end());
    auto const seven = hex("07");
    auto const by_int = map->find_encoded(seven);
    if (BOOST_TEST(by_int != map->end())) {
        BOOST_TEST_EQ(*(*by_int).second.as_str(), "x");
    }
    auto const array_key = hex("91 01");
    auto const by_array = map->find_encoded(array_key);
    if (BOOST_TEST(by_array != map->end())) {
        auto const [key, value] = *by_array;
        BOOST_TEST(key.is_array() && value.is_map());
        BOOST_TEST_EQ(key.offset(), 12u);
        BOOST_TEST(value.as_map()->empty());
    }
    // Pairs are a forward range; keys and values project with the standard views.
    std::vector<std::size_t> key_offsets;
    for (auto const key : *map | std::views::keys) {
        key_offsets.push_back(key.offset());
    }
    BOOST_TEST((key_offsets == std::vector<std::size_t>{1, 9, 12}));
    auto const count = std::ranges::count_if(*map | std::views::values,
                                             [](views::value_view v) { return v.is_str(); });
    BOOST_TEST_EQ(count, 1);
    // Elements, and every descendant in preorder.
    auto const elements = a->as_array();
    BOOST_TEST_EQ(std::ranges::distance(*elements), 2);
    BOOST_TEST_EQ(std::ranges::distance(views::descendants(root)), 11);
    BOOST_TEST(std::ranges::empty(views::descendants(*b)));
    auto const kinds = std::ranges::count_if(views::descendants(root),
                                             [](views::value_view v) { return v.is_str(); });
    BOOST_TEST_EQ(kinds, 3);
    // Handles compare equal when they denote the same record.
    BOOST_TEST(*a == (*map->begin()).second);
    BOOST_TEST(!(*a == root));
}

void scalars() {
    auto const input = hex(
        "9f c3 c2 cc ff d0 80 cf ff ff ff ff ff ff ff ff d3 80 00 00 00 00 00 00 00 ca 3f c0 00 00 "
        "cb 3f b9 99 99 99 99 99 9a a2 c3 28 c4 02 00 ff d5 05 01 02 d6 ff 00 00 00 01 "
        "cb 7f f8 00 00 00 00 00 00 cb 7f f8 00 00 00 00 00 01 ca 7f 80 00 01");
    auto doc = views::parse_view(input);
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    auto const array = doc->root().as_array();
    std::vector<views::value_view> v(array->begin(), array->end());
    if (!BOOST_TEST_EQ(v.size(), 15u)) {
        return;
    }
    BOOST_TEST(*v[0].as_bool() && !*v[1].as_bool());
    BOOST_TEST(v[2].as_bool().error() == mp::errc::type_mismatch);
    BOOST_TEST_EQ(*v[2].as_integer<std::uint8_t>(), 255u);
    BOOST_TEST(v[2].as_integer<std::int8_t>().error() == mp::errc::integer_overflow);
    BOOST_TEST(v[2].format() == mp::format::uint8);
    BOOST_TEST_EQ(*v[3].as_integer<std::int8_t>(), -128);
    BOOST_TEST(v[3].is_negative() && !v[2].is_negative());
    BOOST_TEST(v[3].as_uint64().error() == mp::errc::integer_overflow);
    BOOST_TEST_EQ(*v[4].as_uint64(), (std::numeric_limits<std::uint64_t>::max)());
    BOOST_TEST(v[4].as_int64().error() == mp::errc::integer_overflow);
    BOOST_TEST_EQ(*v[5].as_int64(), (std::numeric_limits<std::int64_t>::min)());
    BOOST_TEST(v[5].as_str().error() == mp::errc::type_mismatch);
    // Floats: exact width, exact narrowing, exact widening.
    BOOST_TEST_EQ(*v[6].as_float(), 1.5f);
    BOOST_TEST_EQ(*v[6].as_double(), 1.5);
    BOOST_TEST_EQ(static_cast<unsigned>(v[6].as_float_bits()->width), 32u);
    BOOST_TEST(v[7].as_float().error() == mp::errc::unsupported_value);
    BOOST_TEST_EQ(*v[7].as_double(), 0.1);
    BOOST_TEST(v[7].as_integer<int>().error() == mp::errc::type_mismatch);
    // Str bytes are raw; the checked accessor validates.
    BOOST_TEST_EQ(v[8].as_str()->size(), 2u);
    BOOST_TEST(v[8].as_utf8().error() == mp::errc::invalid_utf8);
    BOOST_TEST_EQ(v[8].size(), 2u);
    BOOST_TEST_EQ(hex_of(*v[9].as_bin()), "00ff");
    BOOST_TEST(v[9].as_str().error() == mp::errc::type_mismatch);
    BOOST_TEST_EQ(v[10].as_ext()->type, 5);
    BOOST_TEST_EQ(hex_of(v[10].as_ext()->data), "0102");
    BOOST_TEST_EQ(hex_of(v[10].payload()), "0102");
    BOOST_TEST(v[10].as_timestamp().error() == mp::errc::type_mismatch);
    BOOST_TEST_EQ(v[11].as_timestamp()->seconds, 1);
    BOOST_TEST_EQ(v[11].as_ext()->type, -1);
    // A float64 NaN narrows only when its payload fits binary32.
    auto const quiet = v[12].as_float();
    BOOST_TEST(quiet.has_value() && std::isnan(*quiet));
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(*quiet), 0x7fc00000u);
    BOOST_TEST(v[13].as_float().error() == mp::errc::unsupported_value);
    BOOST_TEST_EQ(v[14].as_float_bits()->bits, 0x7f800001u);
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(*v[14].as_float()), 0x7f800001u);
    BOOST_TEST(v[0].payload().empty());
    BOOST_TEST_EQ(v[0].size(), 0u);
}

/** A resource that counts its live bytes, and the requests other than a standard container's own
    bookkeeping (support/bookkeeping.hpp). */
struct tracked final : std::pmr::memory_resource {
    std::size_t live{};
    std::size_t requests{};
    std::size_t largest{};

private:
    void* do_allocate(std::size_t n, std::size_t alignment) override {
        live += n;
        if (!is_bookkeeping(n, alignment)) {
            ++requests;
            largest = (std::max)(largest, n);
        }
        return std::pmr::new_delete_resource()->allocate(n, alignment);
    }

    void do_deallocate(void* p, std::size_t n, std::size_t alignment) override {
        live -= n;
        std::pmr::new_delete_resource()->deallocate(p, n, alignment);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& other) const noexcept override {
        return this == &other;
    }
};

void pmr() {
    tracked memory;
    auto const input = hex("93 01 92 02 03 a1 61");
    {
        auto doc = views::parse_view(input, &memory);
        if (!BOOST_TEST(doc.has_value())) {
            return;
        }
        BOOST_TEST(memory.live > 0);
        auto const requests = memory.requests;
        auto const moved = std::move(*doc);
        BOOST_TEST_EQ(memory.requests, requests);
        BOOST_TEST_EQ(moved.record_count(), 6u);
        BOOST_TEST_EQ(*moved.root().at(1)->at(1)->as_int64(), 3);
    }
    BOOST_TEST_EQ(memory.live, 0u);
    // A failed build releases everything.
    auto const bad = hex("93 01 02 c1");
    BOOST_TEST(!views::parse_view(bad, &memory));
    BOOST_TEST_EQ(memory.live, 0u);
    // A huge claim fails before any record is reserved for it.
    auto const huge = hex("dd ff ff ff ff c0");
    auto const claim = views::parse_view(huge, unlimited(), &memory);
    BOOST_TEST(!claim.has_value());
    if (!claim) {
        auto const expected =
            sizeof(std::size_t) < 8 ? mp::errc::input_limit_exceeded : mp::errc::incomplete;
        BOOST_TEST(claim.error().code == expected);
    }
    BOOST_TEST(memory.largest < 1024);
    BOOST_TEST_EQ(memory.live, 0u);
    // Nothing at all is taken before the first record, not even a container's bookkeeping.
    block_counter untouched;
    BOOST_TEST(!views::parse_view(huge, unlimited(), &untouched));
    BOOST_TEST_EQ(untouched.blocks(), 0u);
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
    auto const refused = views::parse_view(input, std::pmr::null_memory_resource());
    BOOST_TEST(refused.error().code == mp::errc::allocation_failure);
    BOOST_TEST_EQ(refused.error().offset, 0u);
#endif
    // The initial capacity is a hint, never a limit.
    mp::parse_options hinted;
    hinted.initial_index_capacity = 2;
    auto const grown = views::parse_view(input, hinted, &memory);
    BOOST_TEST(grown.has_value());
    BOOST_TEST(!views::parse_view(input, nullptr));
    BOOST_TEST(views::parse_view(input, nullptr).error().code == mp::errc::invalid_argument);
}

void fixed_storage() {
    auto const input = hex("93 01 92 02 03 a1 61");
    std::array<views::index_record, 6> exact{};
    auto doc = views::parse_view(input, exact);
    if (BOOST_TEST(doc.has_value())) {
        BOOST_TEST_EQ(doc->record_count(), 6u);
        BOOST_TEST(agree(by_view(input), by_cursor(input)));
        BOOST_TEST_EQ(*doc->root().at(2)->as_str(), "a");
    }
    std::array<views::index_record, 5> short_by_one{};
    auto const failed = views::parse_view(input, short_by_one);
    BOOST_TEST(failed.error().code == mp::errc::workspace_exhausted);
    BOOST_TEST_EQ(failed.error().offset, 5u);
    // Caller frames too: nothing grows.
    std::array<mp::parser_frame, 1> frames{};
    auto const shallow =
        views::parse_view(input, exact, mp::parse_options(), mp::parser_workspace{frames});
    BOOST_TEST(shallow.error().code == mp::errc::workspace_exhausted);
    BOOST_TEST_EQ(shallow.error().offset, 2u);
    std::array<mp::parser_frame, 2> enough{};
    BOOST_TEST(views::parse_view(input, exact, {}, mp::parser_workspace{enough}).has_value());
    std::vector<views::index_record> records(6);
    BOOST_TEST(views::parse_view(input, records).has_value());
    // Caller records take nothing from any resource, and neither does moving the document: no
    // standard container is constructed, for which a debug MSVC STL would allocate bookkeeping.
    block_counter watched;
    auto* const previous = std::pmr::set_default_resource(&watched);
    {
        std::array<views::index_record, 6> slots{};
        auto kept =
            views::parse_view(input, slots, mp::parse_options(), mp::parser_workspace{enough});
        if (BOOST_TEST(kept.has_value())) {
            auto const moved = std::move(*kept);
            BOOST_TEST_EQ(moved.record_count(), 6u);
            BOOST_TEST_EQ(*moved.root().at(1)->at(1)->as_int64(), 3);
        }
    }
    std::pmr::set_default_resource(previous);
    BOOST_TEST_EQ(watched.blocks(), 0u);
}

void budgets_and_framing() {
    auto const trailing = hex("c0 c0");
    auto const r = views::parse_view(trailing);
    BOOST_TEST(r.error().code == mp::errc::trailing_data);
    BOOST_TEST_EQ(r.error().offset, 1u);
    auto const empty = bytes{};
    BOOST_TEST(views::parse_view(empty).error().code == mp::errc::incomplete);
    mp::parse_options o;
    o.max_depth = 1;
    auto const nested = hex("91 91 c0");
    auto const deep = views::parse_view(nested, o);
    BOOST_TEST(deep.error().code == mp::errc::depth_limit_exceeded);
    BOOST_TEST_EQ(deep.error().offset, 1u);
    o = {};
    o.max_items = 2;
    BOOST_TEST(views::parse_view(nested, o).error().code == mp::errc::item_limit_exceeded);
    o = {};
    o.max_payload_bytes = 1;
    auto const text = hex("a2 61 62");
    BOOST_TEST(views::parse_view(text, o).error().code == mp::errc::payload_limit_exceeded);
    o = {};
    o.max_input_bytes = 2;
    BOOST_TEST(views::parse_view(text, o).error().code == mp::errc::input_limit_exceeded);
    o = {};
    o.timestamps = mp::timestamp_policy::opaque;
    auto const odd = hex("d4 ff 00");
    BOOST_TEST(views::parse_view(odd).error().code == mp::errc::invalid_timestamp);
    BOOST_TEST(views::parse_view(odd, o).has_value());
}

}  // namespace

int main() {
    fixtures();
    navigation();
    scalars();
    pmr();
    fixed_storage();
    budgets_and_framing();
    return boost::report_errors();
}
