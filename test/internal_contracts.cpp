// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/detail/write_packet.hpp>
#include <webcpp/data_formats/bson/detail/stack.hpp>
#include <webcpp/data_formats/cbor/detail/fragment_reader.hpp>
#include <webcpp/data_formats/csv/detail/header_names.hpp>
#include <webcpp/data_formats/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/detail/float.hpp>
#include <webcpp/data_formats/ubjson/detail/ieee.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <string_view>
#include <utility>

namespace {

namespace df = webcpp::data_formats;
namespace be = df::bencode;
namespace cbor = df::cbor;
namespace csv = df::csv;
using namespace std::string_view_literals;

// The script accepts a prefix, then returns an error at a distinct downstream offset.
struct scripted_sink {
    std::size_t accepted_segments{};
    std::size_t calls{};
    std::string captured;

    be::result<void> write(be::byte_view bytes) {
        if (calls++ == accepted_segments) {
            return be::fail(be::errc::insufficient_buffer, 77, be::stage::serialize);
        }
        captured += be::as_text(bytes);
        return {};
    }
};

void segmented_output() {
    be::detail::write_packet packet;
    for (std::size_t i = 0; i < 3; ++i) {
        packet.reset({});
        scripted_sink sink{.accepted_segments = i, .captured = {}};
        BOOST_TEST(packet.integer("-23"));
        auto const result = packet.send(sink);
        BOOST_TEST(!result);
        BOOST_TEST_EQ(sink.calls, i + 1);
        constexpr std::array prefixes{""sv, "i"sv, "i-23"sv};
        BOOST_TEST_EQ(sink.captured, prefixes[i]);
        BOOST_TEST_EQ(packet.total(), prefixes[i].size());
        auto const first = packet.reject(be::errc::invalid_integer);
        BOOST_TEST(first.code == be::errc::insufficient_buffer);
        BOOST_TEST_EQ(first.offset.value, 77u);
        BOOST_TEST(!packet.empty());
    }
    packet.reset({});
    BOOST_TEST(packet.empty());
    BOOST_TEST(!packet.failure());
    BOOST_TEST_EQ(packet.total(), 0u);
    packet.bounds.max_output_size = 5;
    BOOST_TEST(packet.string(be::as_bytes("a\0b")));
    std::array<std::byte, 5> data{};
    BOOST_TEST_EQ(packet.copy_into({}), 0u);
    for (auto& byte : data) {
        BOOST_TEST_EQ(packet.copy_into({&byte, 1}), 1u);
    }
    BOOST_TEST_EQ(be::as_text(data), "3:a\0b"sv);
    BOOST_TEST(packet.empty());
    BOOST_TEST(!packet.marker('e'));
    BOOST_TEST(packet.failure() && packet.failure()->code == be::errc::output_limit_exceeded);
}

class resource_spy final : public std::pmr::memory_resource {
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        auto* block = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        ++calls;
        live += bytes;
        return block;
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
        BOOST_TEST(bytes <= live);
        live -= bytes;
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& other) const noexcept override {
        return this == &other;
    }

public:
    std::size_t calls{};
    std::size_t live{};
};

void stack_ownership() {
    using stack = df::bson::detail::small_stack<std::uint32_t, 2>;
    resource_spy memory;
    {
        stack source(&memory);
        source.push(11, 3);
        source.push(22, 3);
        BOOST_TEST_EQ(memory.calls, 0u);
        source.push(33, 3);
        BOOST_TEST_EQ(memory.live, 3 * sizeof(std::uint32_t));
        stack moved(std::move(source));
        // The stack explicitly promises an empty, reusable source after transfer.
        // NOLINTNEXTLINE(bugprone-use-after-move)
        BOOST_TEST(source.empty());
        source.push(44, 3);
        BOOST_TEST_EQ(source.top(), 44u);
        BOOST_TEST_EQ(moved.pop(), 33u);
        BOOST_TEST_EQ(moved.top(), 22u);
        BOOST_TEST_EQ(moved[0], 11u);
        moved.clear();
        BOOST_TEST(moved.empty());
        for (std::uint32_t n = 0; n < 3; ++n) {
            moved.push(n, 3);
        }
        BOOST_TEST_EQ(memory.calls, 1u);
    }
    BOOST_TEST_EQ(memory.live, 0u);
}

void header_transaction() {
    resource_spy memory;
    {
        csv::detail::header_names names(&memory);
        BOOST_TEST(names.append("over", 3) == csv::errc::header_limit_exceeded);
        BOOST_TEST_EQ(memory.calls, 0u);
        for (auto const name : {"z"sv, "a"sv, "z"sv, "a"sv}) {
            auto const offset = 0x100000000ULL + names.size();
            BOOST_TEST(names.append(name, 4) == csv::errc::success);
            BOOST_TEST(names.finish(offset) == csv::errc::success);
        }
        BOOST_TEST_EQ(names.room(2), 0u);
        BOOST_TEST(names.append("!", 4) == csv::errc::header_limit_exceeded);
        csv::errc ec{};
        auto const first = names.duplicate(ec);
        BOOST_TEST(ec == csv::errc::success);
        BOOST_TEST(first && *first == 2);
        BOOST_TEST_EQ(names.offset(2), 0x100000002ULL);
        BOOST_TEST_EQ(names[0], "z"sv);
        auto const calls = memory.calls;
        names.clear();
        BOOST_TEST_EQ(names.size(), 0u);
        BOOST_TEST_EQ(names.room(4), 4u);
        BOOST_TEST(names.append("n", 4) == csv::errc::success);
        BOOST_TEST(names.append("ew", 4) == csv::errc::success);
        BOOST_TEST(names.finish(1) == csv::errc::success);
        BOOST_TEST_EQ(names[0], "new"sv);
        BOOST_TEST_EQ(memory.calls, calls);
    }
    BOOST_TEST_EQ(memory.live, 0u);
}

void fragment_mapping() {
    // The outer string holds 42 61 62, itself a byte string containing "ab".
    // Its first chunk ends between the inner head and the first payload byte.
    constexpr std::array<std::uint8_t, 8> input{0x5f, 0x41, 0x42, 0x40, 0x42, 0x61, 0x62, 0xff};
    using traits = cbor::default_traits;
    cbor::detail::fragment_reader<traits> reader(input);
    cbor::detail::traversal_state work;
    cbor::read_options options;
    auto const outer = cbor::detail::read_wire_header<traits>(reader, 0, options, work);
    if (!outer || !reader.push(*outer, options, work)) {
        BOOST_ERROR("outer projection failed");
        return;
    }
    BOOST_TEST_EQ(reader.size(), 3u);
    BOOST_TEST_EQ(reader.physical(0), 2u);
    BOOST_TEST_EQ(reader.physical(2), 6u);
    BOOST_TEST_EQ(reader.physical(1), 5u);
    auto const inner = cbor::detail::read_wire_header<traits>(reader, 0, options, work);
    if (!inner || !reader.push(*inner, options, work)) {
        BOOST_ERROR("inner projection failed");
        return;
    }
    BOOST_TEST_EQ(reader.size(), 2u);
    BOOST_TEST_EQ(reader[0], 0x61);
    BOOST_TEST_EQ(reader[1], 0x62);
    BOOST_TEST_EQ(reader.physical(2), 7u);
    reader.pop();
    reader.pop();
    BOOST_TEST_EQ(reader.size(), input.size());
    BOOST_TEST_EQ(reader.physical(1), 1u);
    options.max_items = work.examined;
    auto const refused = reader.push(*outer, options, work);
    BOOST_TEST(!refused && refused.error().code == cbor::errc::size_limit);
    BOOST_TEST_EQ(reader.size(), input.size());
}

void floating_point_bits() {
    namespace mp = df::message_pack::detail;
    namespace ub = df::ubjson::detail;
    for (auto const bits : {
             0u,
             0x80000000u,
             0x00000001u,
             0x007fffffu,
             0x00800000u,
             0x7f7fffffu,
             0xff800000u,
             0x7f800000u,
             0xffc12345u,
         }) {
        auto const wide = mp::widen_binary32(bits);
        BOOST_TEST_EQ(wide, ub::widen_binary32(bits));
        std::uint32_t out{};
        BOOST_TEST(mp::narrow_exactly(std::bit_cast<double>(wide), out));
        BOOST_TEST_EQ(out, bits);
        BOOST_TEST(ub::exact_binary32(wide) == bits);
    }
    for (auto const bits : {0x3ff0000000000001ULL, 0x7ff8000000000001ULL, 0x0000000000000001ULL}) {
        std::uint32_t out = 19;
        BOOST_TEST(!mp::narrow_exactly(std::bit_cast<double>(bits), out));
        BOOST_TEST_EQ(out, 19u);
        BOOST_TEST(!ub::exact_binary32(bits));
    }
}

bool valid_prefix(unsigned first, unsigned second, unsigned count) {
    constexpr std::array minimum{0u, 0u, 0x80u, 0x800u, 0x10000u};
    auto scalar = ((first & (0x7fu >> count)) * 64) + (second & 63u);
    for (unsigned i = 2; i < count; ++i) {
        scalar *= 64;
    }
    return first >= 0xc2 && first <= 0xf4 && second >= 128 && second < 192 &&
           scalar >= minimum[count] && scalar <= 0x10ffff && (scalar < 0xd800 || scalar > 0xdfff);
}

// Use scalar ranges as the oracle for two-byte prefixes of every multibyte form.
void text_boundaries() {
    static_assert(df::detail::valid_utf8_text("\0\xf4\x8f\xbf\xbf"sv));
    static_assert(!df::detail::valid_utf8_text("\xed\xa0\x80"sv));
    for (unsigned first = 128; first < 256; ++first) {
        for (unsigned second = 0; second < 256; ++second) {
            auto const count =
                2u + static_cast<unsigned>(first >= 224) + static_cast<unsigned>(first >= 240);
            std::array const data{
                static_cast<std::byte>(first),
                static_cast<std::byte>(second),
                std::byte{0x80},
                std::byte{0x80},
            };
            BOOST_TEST(df::detail::valid_utf8_units(data.data(), count) ==
                       valid_prefix(first, second, count));
            BOOST_TEST(!df::detail::valid_utf8_units(data.data(), count - 1));
        }
    }
}

}  // namespace

int main() {
    segmented_output();
    stack_ownership();
    header_transaction();
    fragment_mapping();
    floating_point_bits();
    text_boundaries();
    return boost::report_errors();
}
