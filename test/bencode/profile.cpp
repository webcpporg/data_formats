// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/codecs.hpp>
#include "../support/result.hpp"

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <cstdint>
#include <ranges>
#include <string>
#include <webcpp/data_formats/bencode/adapters.hpp>

namespace be = webcpp::data_formats::bencode;
namespace views = be::views;
using namespace std::literals;
using boost::system::error_code;

namespace {

struct example_row {
    std::string name;
    std::uint64_t length{};
};
BOOST_DESCRIBE_STRUCT(example_row, (), (name, length))

static_assert(std::ranges::forward_range<views::array_view>);
static_assert(std::ranges::forward_range<views::object_view>);
static_assert(std::same_as<views::object_view::key_type, std::span<std::byte const>>);

void check_wire() {
    for (auto const* input : {"d1:ai1e1:ai2ee", "d1:bi1e1:ai2ee"}) {
        BOOST_TEST(!views::parse_view(be::as_bytes(input)));
        BOOST_TEST(!views::inspect_view(be::as_bytes(input)));
    }
    auto canonical =
        views::parse_view(be::as_bytes("d1:\x7f"
                                       "i0e1:\x80"
                                       "i1ee"sv));
    if (!BOOST_TEST(canonical.has_value())) {
        return;
    }
    auto obj = canonical->root().try_as_object();
    if (!BOOST_TEST(obj.has_value())) {
        return;
    }
    auto const first = obj->begin();
    auto next = first;
    ++next;
    BOOST_TEST((*first).first.front() == std::byte{0x7f});
    BOOST_TEST((*next).first.front() == std::byte{0x80});
    auto info = views::find_view(be::as_bytes("d4:infod4:name1:xee"), "info");
    if (!BOOST_TEST(info.has_value())) {
        return;
    }
    BOOST_TEST(info->source_range().begin.value == 7 && info->source_range().end.value == 18);
    BOOST_TEST(be::as_text(info->encoded_bytes()) == "d4:name1:xe");
    be::parse_options opts;
    opts.limits.max_depth = 1;
    auto const deep = views::parse_view(be::as_bytes("llee"), opts);
    BOOST_TEST(!deep && deep.error().code == be::errc::depth_limit_exceeded);
}

void check_boundaries() {
    std::vector<example_row> rows;
    be::parser_for<decltype(rows)> parser(be::parse_options(), &rows);
    error_code ec;
    constexpr auto partial = "ld6:lengthi42e4:name3:a"sv;
    BOOST_TEST(parser.write_some(true, partial.data(), partial.size(), ec) == partial.size() &&
               !ec);
    BOOST_TEST(parser.write_some(true, nullptr, 0, ec) == 0 && !ec && !parser.done());
    BOOST_TEST(parser.write_some(false, nullptr, 0, ec) == 0 && ec == be::errc::incomplete_string);
    BOOST_TEST(parser.write_some(false, "le", 2, ec) == 0 && ec == be::errc::incomplete_string);
    parser.reset();
    BOOST_TEST(parser.write_some(false, "leX", 3, ec) == 2 && parser.done() && !ec);
    ec = webcpp::codecs::decode_into(be::format(), "leX", rows).error();
    BOOST_TEST(ec == be::errc::trailing_data);
    parser.reset();
    parser.fail(be::make_error_code(be::errc::sink_error));
    BOOST_TEST(parser.write_some(false, "le", 2, ec) == 0 && ec == be::errc::sink_error);
    parser.reset();
    BOOST_TEST(parser.write_some(false, "le", 2, ec) == 2 && !ec && parser.done());
}

void check_output() {
    std::vector<example_row> const rows{{.name = "x", .length = 42}};
    be::serializer s;
    s.reset(&rows);
    std::string encoded;
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): read() takes the array's capacity from its type
    char buf[1];
    error_code ec;
    while (!s.done()) {
        auto const chunk = s.read(buf, ec);
        if (!BOOST_TEST(!ec && chunk.size() == 1)) {
            return;
        }
        encoded.append(chunk);
    }
    BOOST_TEST(encoded == "ld6:lengthi42e4:name1:xee");
    BOOST_TEST(test_support::take(webcpp::codecs::encode(be::format(), rows,
                                                         webcpp::codecs::tokens::return_string),
                                  ec) == encoded &&
               !ec);
    be::count_sink count;
    be::encoder writer(count);
    BOOST_TEST(writer.begin_object().has_value());
    BOOST_TEST(writer.key("z").has_value());
    BOOST_TEST(writer.integer(42).has_value());
    auto const bad = writer.key("a");
    auto const again = writer.finish();
    BOOST_TEST(!bad && bad.error().code == be::errc::unordered_dictionary_keys);
    BOOST_TEST(!again && again.error().code == bad.error().code);
    BOOST_TEST(count.bytes_written() == 8);
}

}  // namespace

int main() {
    check_wire();
    check_boundaries();
    check_output();
    return boost::report_errors();
}
