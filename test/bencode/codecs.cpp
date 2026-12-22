// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/codecs/hex.hpp>
#include <webcpp/data_formats/bencode/adapters.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace be = webcpp::data_formats::bencode;
namespace codecs = webcpp::codecs;
using namespace std::string_view_literals;

namespace {

struct file {
    std::string name;
    std::uint64_t length{};
    bool operator==(file const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file, (), (name, length))
using files = boost::container::vector<file>;

static_assert(codecs::encodable<file, be::format> && codecs::decodable<file, be::format>);
static_assert(codecs::encodable<files, be::format> && codecs::decodable<files, be::format>);
static_assert(codecs::encodable<std::array<file, 2>, be::format>);
static_assert(!codecs::decodable<std::array<file, 2>, be::format>);
static_assert(!codecs::encodable<bool, be::format>);
static_assert(!codecs::decodable<double, be::format>);

void round_trip() {
    be::format const fmt;
    file const binary{.name = std::string("A\0\xff", 3), .length = 42};
    auto one = codecs::encode(fmt, binary);
    if (!BOOST_TEST(one.has_value())) {
        return;
    }
    BOOST_TEST(be::as_text(std::as_bytes(std::span(*one))) ==
               "d6:lengthi42e4:name3:A\0\xff"
               "e"sv);
    auto single = codecs::decode<file>(fmt, *one);
    BOOST_TEST(single && *single == binary);

    files const input{binary, {.name = "b", .length = 7}};
    constexpr auto expected =
        "ld6:lengthi42e4:name3:A\0\xff"
        "ed6:lengthi7e4:name1:bee"sv;
    BOOST_TEST_EQ(codecs::encoded_size(fmt, input), expected.size());
    auto wire = codecs::encode(fmt, input);
    if (!BOOST_TEST(wire.has_value())) {
        return;
    }
    BOOST_TEST(be::as_text(std::as_bytes(std::span(*wire))) == expected);
    auto copy = codecs::decode<files>(fmt, *wire);
    BOOST_TEST(copy && *copy == input);

    std::array<std::uint8_t, expected.size() + 1> raw{};
    raw.fill(0xcc);
    auto exact = codecs::encode(fmt, input, std::span<std::uint8_t>(raw));
    BOOST_TEST(exact && *exact == expected.size());
    BOOST_TEST(raw.back() == 0xcc);
    BOOST_TEST(be::as_text(std::as_bytes(std::span(raw).first(expected.size()))) == expected);

    raw.fill(0xcc);
    auto const short_result =
        codecs::encode(fmt, input, std::span<std::uint8_t>(raw).first(expected.size() - 1));
    BOOST_TEST(!short_result && short_result.error() == codecs::error::output_too_small);
    BOOST_TEST(std::ranges::all_of(raw, [](auto x) { return x == 0xcc; }));

    // Check a payload larger than the serializer buffer with every possible octet.
    file big{};
    for (unsigned int i = 0; i < 10240; ++i) {
        big.name.push_back(static_cast<char>(i % 256));
    }
    auto large = codecs::encode(fmt, big);
    if (BOOST_TEST(large.has_value())) {
        BOOST_TEST_EQ(large->size(), codecs::encoded_size(fmt, big));
        auto const expected_big = "d6:lengthi0e4:name10240:" + big.name + "e";
        BOOST_TEST(be::as_text(std::as_bytes(std::span(*large))) == expected_big);
        auto const chars = codecs::encode(fmt, big, codecs::tokens::return_string);
        BOOST_TEST(chars && *chars == expected_big);
        auto restored = codecs::decode<file>(fmt, *large);
        BOOST_TEST(restored && *restored == big);
    }
    // Text requires a separate, explicitly selected Codecs format.
    auto const chain = codecs::over{codecs::formats::hex, fmt};
    auto hex = codecs::encode(chain, input);
    if (BOOST_TEST(hex.has_value())) {
        BOOST_TEST_EQ(hex->size(), 2 * expected.size());
        auto restored = codecs::decode<files>(chain, *hex);
        BOOST_TEST(restored && *restored == input);
    }
    auto empty = codecs::encode(fmt, files{});
    BOOST_TEST(empty && be::as_text(std::as_bytes(std::span(*empty))) == "le");
}

void errors() {
    be::format fmt;
    auto const read = [&](std::string_view s) {
        return codecs::decode<file>(
            fmt, std::span(reinterpret_cast<std::uint8_t const*>(s.data()), s.size()));
    };
    auto const overflow = read("d6:lengthi-1e4:name0:e");
    BOOST_TEST(!overflow && overflow.error() == be::errc::integer_overflow);
    auto const suffix = read("d6:lengthi42e4:name0:ex");
    BOOST_TEST(!suffix && suffix.error() == be::errc::trailing_data);
    auto const missing = read("d6:lengthi42e4:name0:");
    BOOST_TEST(!missing && missing.error() == be::errc::incomplete_document);
    auto const wrong_order = read("d4:name0:6:lengthi42ee");
    BOOST_TEST(!wrong_order);
    auto const duplicate = read("d6:lengthi42e6:lengthi42ee");
    BOOST_TEST(!duplicate);
    fmt.limits.max_depth = 0;
    auto const depth = codecs::encode(fmt, file{});
    BOOST_TEST(!depth && depth.error() == be::errc::depth_limit_exceeded);
    auto const denied = read("d6:lengthi42e4:name0:e");
    BOOST_TEST(!denied && denied.error() == be::errc::depth_limit_exceeded);
    fmt = {};
    fmt.limits.max_output_size = 3;
    auto const refused = codecs::encode(fmt, file{});
    BOOST_TEST_EQ(codecs::encoded_size(fmt, file{}), (std::numeric_limits<std::size_t>::max)());
    BOOST_TEST(!refused && refused.error() == codecs::error::input_too_long);
}

}  // namespace

int main() {
    round_trip();
    errors();
    return boost::report_errors();
}
