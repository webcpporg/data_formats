// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include "support/formats.hpp"

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <cstdint>
#include <list>
#include <map>
#include <memory_resource>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace df = webcpp::data_formats;
namespace codecs = webcpp::codecs;

struct item {
    std::string name;
    std::int32_t count{};
    bool operator==(item const&) const = default;
};
BOOST_DESCRIBE_STRUCT(item, (), (name, count))

struct batch {
    std::pmr::vector<item> entries;
};
BOOST_DESCRIBE_STRUCT(batch, (), (entries))

// Remember the resource used to fill the vector before its final insertion.
// A move into a container with another allocator could mask a temporary allocation.
struct tracked_values : std::pmr::vector<int> {
    using base = std::pmr::vector<int>;
    using base::base;
    std::pmr::memory_resource* origin = get_allocator().resource();

    tracked_values(tracked_values&& from, allocator_type const& allocator)
        : base(std::move(static_cast<base&>(from)), allocator), origin(from.origin) {}
};

template <class Format>
void check_staged_allocators(Format const& format) {
    std::map<std::string, std::vector<int>> const input{{"x", {1, 2}}};
    auto const bytes = codecs::encode(format, input);
    if (!BOOST_TEST(bytes.has_value())) {
        return;
    }
    std::pmr::monotonic_buffer_resource pool;
    std::pmr::map<std::string, tracked_values> out(&pool);
    if (!BOOST_TEST(codecs::decode_into(format, *bytes, out).has_value()) ||
        !BOOST_TEST(out.size() == 1)) {
        return;
    }
    auto const& values = out.begin()->second;
    BOOST_TEST(values.origin == &pool);
    BOOST_TEST(values.get_allocator().resource() == &pool);
    BOOST_TEST(values.size() == 2 && values[0] == 1 && values[1] == 2);
}

void check_list_allocator() {
    // MessagePack [[1, 2]] reaches the checked insertion path for a non-vector sequence.
    constexpr std::array<std::uint8_t, 4> input{0x91, 0x92, 0x01, 0x02};
    std::pmr::monotonic_buffer_resource pool;
    std::pmr::list<tracked_values> out(&pool);
    auto const result = codecs::decode_into(df::message_pack::formats::message_pack, input, out);
    if (!BOOST_TEST(result.has_value() && out.size() == 1)) {
        return;
    }
    auto const& values = out.front();
    BOOST_TEST(values.origin == &pool);
    BOOST_TEST(values.get_allocator().resource() == &pool);
    BOOST_TEST(values.size() == 2 && values[0] == 1 && values[1] == 2);
}

template <class Format>
void check_nested(Format const& format) {
    batch source;
    source.entries.push_back(item{.name = std::string(96, 'a'), .count = 8});
    auto const bytes = codecs::encode(format, source);
    if (!BOOST_TEST(bytes.has_value())) {
        return;
    }
    std::pmr::monotonic_buffer_resource pool;
    batch destination{.entries = std::pmr::vector<item>(&pool)};
    destination.entries.reserve(8);
    destination.entries.resize(3);
    destination.entries.front().name.reserve(256);
    auto const* const records = destination.entries.data();
    auto const* const buffer = destination.entries.front().name.data();
    BOOST_TEST(codecs::decode_into(format, *bytes, destination).has_value());
    BOOST_TEST(destination.entries.get_allocator().resource() == &pool);
    BOOST_TEST(destination.entries.data() == records);
    if (BOOST_TEST(destination.entries == source.entries)) {
        BOOST_TEST(destination.entries.front().name.data() == buffer);
        BOOST_TEST(destination.entries.front().name.capacity() >= 256);
    }
    source.entries.clear();
    auto const empty = codecs::encode(format, source);
    if (BOOST_TEST(empty.has_value())) {
        BOOST_TEST(codecs::decode_into(format, *empty, destination).has_value());
        BOOST_TEST(destination.entries.empty());
        BOOST_TEST(destination.entries.capacity() >= 8);
    }
}

template <class Format>
void check(Format const& format) {
    item const source{.name = std::string(80, 'x'), .count = 42};
    auto const bytes = codecs::encode(format, source);
    if (!BOOST_TEST(bytes.has_value())) {
        return;
    }
    item destination{.name = "stale", .count = -1};
    destination.name.reserve(256);
    auto const* const storage = destination.name.data();
    BOOST_TEST(codecs::decode_into(format, *bytes, destination).has_value());
    BOOST_TEST(destination == source);
    BOOST_TEST(destination.name.data() == storage);

    auto empty = *bytes;
    empty.clear();
    auto const failed = codecs::decode_into(format, empty, destination);
    BOOST_TEST(!failed);
    BOOST_TEST(failed.error());
    BOOST_TEST(codecs::decode_into(format, *bytes, destination).has_value());
    BOOST_TEST(destination == source);
    BOOST_TEST(destination.name.data() == storage);
}
}  // namespace

int main() {
    namespace formats = webcpp::test::formats;
    formats::each([]<class Case>(Case const& fixture) {
        typename Case::format_type const format{};
        check(format);
        if constexpr (Case::root == formats::root_kind::table) {
            BOOST_TEST(!fixture.nested_exclusion.empty());
        } else {
            BOOST_TEST(fixture.nested_exclusion.empty());
            check_nested(format);
            check_staged_allocators(format);
        }
    });
    check_list_allocator();
    return boost::report_errors();
}
