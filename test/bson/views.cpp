// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Borrowed views: complete indexes over every fixture, exact intervals,
// payloads, repeated names, PMR and fixed storage, limits and lifetime.

#include "bookkeeping.hpp"
#include "fixtures.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson/views.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <memory_resource>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
namespace views = bson::views;
using namespace webcpp::test;
using bson::errc;

/** Every interval lies in the input and agrees with the cursor's events. */
// The fixtures are indexed with the default limits, so recursion stops at max_depth (128).
// NOLINTNEXTLINE(misc-no-recursion)
void check_intervals(views::value_view v, bson::byte_view input) {
    auto const bytes = v.encoded_bytes();
    BOOST_TEST(bytes.data() >= input.data());
    BOOST_TEST(bytes.data() + bytes.size() <= input.data() + input.size());
    BOOST_TEST_EQ(static_cast<std::size_t>(bytes.data() - input.data()), v.offset());
    auto const element = v.element_bytes();
    BOOST_TEST(element.data() + element.size() == bytes.data() + bytes.size());
    if (!v.key().empty() || element.size() != bytes.size()) {
        BOOST_TEST_EQ(static_cast<std::uint8_t>(element[0]), static_cast<std::uint8_t>(v.kind()));
        BOOST_TEST(v.key().data() == reinterpret_cast<char const*>(element.data()) + 1);
    }
    if (auto members = v.as_document()) {
        BOOST_TEST(members->encoded_bytes().data() == bytes.data());
        std::size_t n = 0;
        for (auto [k, child] : *members) {
            BOOST_TEST(k == child.key());
            check_intervals(child, input);
            ++n;
        }
        BOOST_TEST_EQ(n, members->size());
    } else if (auto elements = v.as_array()) {
        std::size_t n = 0;
        for (auto const child : *elements) {
            BOOST_TEST_EQ(child.key(), std::to_string(n));
            check_intervals(child, input);
            ++n;
        }
        BOOST_TEST_EQ(n, elements->size());
    } else if (auto code = v.as_code_with_scope()) {
        for (auto [k, child] : code->scope) {
            check_intervals(child, input);
        }
    }
}

// An index over every fixture: same trace as the cursor, exact intervals.
void every_fixture() {
    for (auto const& input : valid_fixtures()) {
        auto doc = views::parse_view(input);
        require(BOOST_TEST(doc.has_value()));
        auto const root = doc->root();
        BOOST_TEST(root.is_document());
        BOOST_TEST(root.encoded_bytes().data() == input.data());
        BOOST_TEST_EQ(root.encoded_bytes().size(), input.size());
        BOOST_TEST(root.key().empty());
        BOOST_TEST(doc->source().data() == input.data());
        check_intervals(root, input);
        std::string trace;
        walk(root, trace);
        BOOST_TEST_EQ(trace, via_cursor(input).trace);
    }
    for (auto const& b : broken_fixtures()) {
        auto const doc = views::parse_view(b.input);
        BOOST_TEST(!doc);
        BOOST_TEST(doc.error().code == b.code);
        BOOST_TEST_EQ(doc.error().offset, b.offset);
    }
}

// Exact intervals and payloads of each kind of value.
void payloads() {
    auto const input = doc({
        elem(0x02, "s", str("hey")),
        elem(0x05, "b", binary(4, hex("aabb"))),
        elem(0x05, "o", hex("06000000 02 02000000 ccdd")),
        elem(0x03, "d", doc({elem(0x0a, "n", {})})),
        elem(0x10, "i", i32(5)),
    });
    auto doc = views::parse_view(input);
    require(BOOST_TEST(doc.has_value()));
    auto const root = doc->root();
    auto const s = *root.at("s");
    BOOST_TEST_EQ(s.offset(), 7u);
    BOOST_TEST_EQ(to_hex(s.encoded_bytes()), "0400000068657900");
    BOOST_TEST_EQ(to_hex(s.element_bytes()),
                  "02730004000000686579"
                  "00");
    BOOST_TEST_EQ(bson::as_text(s.payload()), "hey");
    auto const b = *root.at("b");
    BOOST_TEST_EQ(to_hex(b.payload()), "aabb");
    BOOST_TEST_EQ(b.as_binary()->subtype, 4);
    auto const o = *root.at("o");
    BOOST_TEST_EQ(to_hex(o.payload()), "ccdd");
    BOOST_TEST_EQ(to_hex(o.encoded_bytes()),
                  "06000000020200000"
                  "0ccdd");
    auto const d = *root.at("d");
    BOOST_TEST_EQ(to_hex(d.payload()), "0a6e00");
    BOOST_TEST_EQ(to_hex(d.encoded_bytes()), "080000000a6e0000");
    auto const i = *root.at("i");
    BOOST_TEST_EQ(to_hex(i.payload()), "05000000");
    BOOST_TEST_EQ(*i.to_integer<std::uint8_t>(), 5);
}

// Repeated names are preserved: iteration sees both, lookup the first.
void repeated_names() {
    auto const input =
        doc({elem(0x10, "x", i32(1)), elem(0x10, "y", i32(2)), elem(0x10, "x", i32(3))});
    auto doc = views::parse_view(input);
    require(BOOST_TEST(doc.has_value()));
    auto const members = *doc->root().as_document();
    BOOST_TEST_EQ(members.size(), 3u);
    BOOST_TEST_EQ(members.count("x"), 2u);
    BOOST_TEST_EQ(members.count("z"), 0u);
    BOOST_TEST_EQ(*members.at("x")->as_int32(), 1);
    std::vector<int> xs;
    for (auto [k, v] : members) {
        if (k == "x") {
            xs.push_back(*v.as_int32());
        }
    }
    BOOST_TEST((xs == std::vector<int>{1, 3}));
    BOOST_TEST(members.find("z") == members.end());
}

// Exact integer reads into any integer type.
void integers() {
    auto const input = doc({
        elem(0x10, "a", i32(-5)),
        elem(0x12, "b", le(1ULL << 40U, 8)),
        elem(0x12, "c", le(static_cast<std::uint64_t>(-1), 8)),
        elem(0x01, "d", le(0, 8)),
    });
    auto doc = views::parse_view(input);
    require(BOOST_TEST(doc.has_value()));
    auto const root = doc->root();
    BOOST_TEST_EQ(*root.at("a")->to_integer<int>(), -5);
    BOOST_TEST(root.at("a")->to_integer<unsigned>().error() == errc::integer_overflow);
    BOOST_TEST_EQ(*root.at("b")->to_integer<std::uint64_t>(), 1ULL << 40U);
    BOOST_TEST(root.at("b")->to_integer<std::int32_t>().error() == errc::integer_overflow);
    BOOST_TEST_EQ(*root.at("c")->to_integer<std::int8_t>(), -1);
    BOOST_TEST(root.at("d")->to_integer<int>().error() == errc::type_mismatch);
}

/** Track live bytes and allocations of one resource. A standard container's
    own block (bookkeeping.hpp) is live while it is held, and counted by
    all_allocations only: it is no record of the index. */
struct tracked final : std::pmr::memory_resource {
    std::size_t live{};
    std::size_t allocations{};
    std::size_t all_allocations{};

private:
    void* do_allocate(std::size_t n, std::size_t a) override {
        live += n;
        ++all_allocations;
        if (!is_bookkeeping(n, a)) {
            ++allocations;
        }
        return std::pmr::new_delete_resource()->allocate(n, a);
    }

    void do_deallocate(void* p, std::size_t n, std::size_t a) override {
        BOOST_TEST(n <= live);
        live -= n;
        std::pmr::new_delete_resource()->deallocate(p, n, a);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& o) const noexcept override {
        return this == &o;
    }
};

// Records come from the caller's resource, moves keep handles, nothing leaks.
// The counts leave out a standard container's own block (bookkeeping.hpp).
void pmr() {
    auto const input = valid_fixtures()[3];
    tracked memory;
    {
        auto parsed = views::parse_view(input, &memory);
        require(BOOST_TEST(parsed.has_value()));
        BOOST_TEST(memory.live > 0);
        auto const allocations = memory.allocations;
        auto const root = parsed->root();
        auto const moved = std::move(*parsed);
        // A move allocates no record.
        BOOST_TEST_EQ(memory.allocations, allocations);
        // The records did not move: earlier handles still read them.
        BOOST_TEST_EQ(*root.at("after")->as_int32(), 7);
        BOOST_TEST_EQ(*moved.root().at("after")->as_int32(), 7);
        BOOST_TEST_EQ(moved.record_count(), 6u);
    }
    BOOST_TEST_EQ(memory.live, 0u);
    // A failed build releases everything.
    auto const bad = broken_fixtures()[9].input;
    BOOST_TEST(!views::parse_view(bad, &memory));
    BOOST_TEST_EQ(memory.live, 0u);
    // A null resource is an argument error, not a crash.
    auto const null = views::parse_view(input, nullptr);
    BOOST_TEST(!null && null.error().code == errc::invalid_argument);
#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
    auto* const refuse = std::pmr::null_memory_resource();
    auto const rejected = views::parse_view(input, refuse);
    BOOST_TEST(!rejected && rejected.error().code == errc::allocation_failure);
    BOOST_TEST(!rejected && rejected.error().offset == 0);
    auto deep = doc({});
    for (std::size_t i = 0; i < 16; ++i) {
        deep = doc({elem(0x03, "a", deep)});
    }
    std::array<views::index_record, 17> slots;
    auto const exhausted = views::parse_view(deep, slots, bson::parse_options(), refuse);
    BOOST_TEST(!exhausted && exhausted.error().code == errc::allocation_failure);
    BOOST_TEST(!exhausted && exhausted.error().offset > 0);
#endif
    // An estimate reserves once for a document that fits it.
    tracked hinted;
    bson::parse_options o;
    o.initial_index_capacity = 64;
    {
        auto const parsed = views::parse_view(input, o, &hinted);
        BOOST_TEST(parsed.has_value());
        BOOST_TEST_EQ(hinted.allocations, 1u);
    }
}

// Fixed storage: exact capacity works, one record less is workspace_exhausted.
void fixed_storage() {
    auto const input = valid_fixtures()[3];
    std::array<views::index_record, 6> exact;
    auto parsed =
        views::parse_view(input, exact, bson::parse_options(), std::pmr::null_memory_resource());
    require(BOOST_TEST(parsed.has_value()));
    BOOST_TEST_EQ(parsed->record_count(), 6u);
    BOOST_TEST_EQ(*parsed->root().at("o")->at("a")->at(std::size_t{1})->as_bool(), true);
    std::array<views::index_record, 5> small;
    auto const short_of_one = views::parse_view(input, small);
    BOOST_TEST(!short_of_one);
    BOOST_TEST(short_of_one.error().code == errc::workspace_exhausted);
    BOOST_TEST_EQ(short_of_one.error().offset, 34u);
    std::vector<views::index_record> spare(100);
    auto const in_vector = views::parse_view(input, spare);
    BOOST_TEST(in_vector.has_value());
}

// Over caller storage nothing at all is allocated, from any resource, not even
// the block a debug MSVC container takes from its allocator whenever it is
// constructed or moved: no container is built, so a document over the null
// resource neither throws nor ends the program, when it is built or moved.
void fixed_storage_allocates_nothing() {
    auto const input = valid_fixtures()[3];
    std::array<views::index_record, 6> first;
    std::array<views::index_record, 6> second;
    std::array<views::index_record, 6> third;
    tracked frames;
    tracked fallback;
    auto const build = [&] {
        auto parsed = views::parse_view(input, first, bson::parse_options(), &frames);
        if (BOOST_TEST(parsed.has_value())) {
            auto const moved = std::move(*parsed);
            BOOST_TEST_EQ(moved.record_count(), 6u);
            BOOST_TEST_EQ(*moved.root().at("after")->as_int32(), 7);
        }
        // Frames from the default resource, which is fallback here.
        auto const by_default = views::parse_view(input, second);
        BOOST_TEST(by_default.has_value());
        auto const forbidden = views::parse_view(input, third, bson::parse_options(),
                                                 std::pmr::null_memory_resource());
        if (BOOST_TEST(forbidden.has_value())) {
            BOOST_TEST_EQ(*forbidden->root().at("o")->at("a")->at(std::size_t{1})->as_bool(), true);
        }
    };
    auto* const previous = std::pmr::set_default_resource(&fallback);
    BOOST_TEST_NO_THROW(build());
    static_cast<void>(std::pmr::set_default_resource(previous));
    BOOST_TEST_EQ(frames.all_allocations, 0u);
    BOOST_TEST_EQ(fallback.all_allocations, 0u);
}

// Limits apply to views exactly as to the other readers.
void limits() {
    auto const input = valid_fixtures()[3];
    bson::parse_options o;
    o.limits.max_depth = 2;
    auto const parsed = views::parse_view(input, o);
    BOOST_TEST(!parsed);
    BOOST_TEST(parsed.error().code == errc::depth_limit_exceeded);
    BOOST_TEST_EQ(parsed.error().offset, 14u);
    o.limits.max_depth = 3;
    BOOST_TEST(views::parse_view(input, o).has_value());
    // Trailing bytes after the single document.
    auto with = input;
    with.push_back(std::byte{0});
    auto const trailing = views::parse_view(with);
    BOOST_TEST(!trailing && trailing.error().code == errc::trailing_data);
    BOOST_TEST_EQ(trailing.error().offset, input.size());
}

// Ranges are forward, sized and cheap to copy; arrays index by position.
void ranges() {
    auto const input = doc({
        elem(0x04, "a",
             doc({elem(0x10, "0", i32(10)), elem(0x10, "1", i32(11)), elem(0x10, "2", i32(12))})),
    });
    auto parsed = views::parse_view(input);
    require(BOOST_TEST(parsed.has_value()));
    auto const a = *parsed->root().at("a")->as_array();
    BOOST_TEST_EQ(a.size(), 3u);
    BOOST_TEST(!a.empty());
    BOOST_TEST_EQ(*a.at(2)->as_int32(), 12);
    BOOST_TEST(a.at(3).error() == errc::index_out_of_range);
    int sum = 0;
    for (auto const v : a) {
        sum += *v.as_int32();
    }
    BOOST_TEST_EQ(sum, 33);
    auto it = a.begin();
    auto const copy = it++;
    BOOST_TEST(copy == a.begin());
    BOOST_TEST(it != a.begin());
    BOOST_TEST_EQ(std::ranges::distance(a), 3);
    auto empty = views::parse_view(valid_fixtures()[1]);
    BOOST_TEST(empty->root().as_document()->empty());
}

}  // namespace

int main() {
    every_fixture();
    payloads();
    repeated_names();
    integers();
    pmr();
    fixed_storage();
    fixed_storage_allocates_nothing();
    limits();
    ranges();
    return boost::report_errors();
}
