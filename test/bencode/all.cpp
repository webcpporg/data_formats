// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/codecs.hpp>
#include "../support/result.hpp"

#include <webcpp/data_formats/bencode.hpp>

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace be = webcpp::data_formats::bencode;
using namespace std::literals;

namespace {

struct file_info {
    std::string name;
    std::uint64_t length{};
    bool operator==(file_info const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_info, (), (name, length))

}  // namespace

int main() {
    constexpr auto wire = "ld6:lengthi42e4:name3:a\0bee"sv;
    using files = std::vector<file_info>;
    auto const input = be::as_bytes(wire);
    auto doc = be::views::parse_view(input);
    if (!BOOST_TEST(doc.has_value())) {
        return boost::report_errors();
    }

    files indexed;
    boost::system::error_code ec;
    be::adapters::project(doc->root(), indexed, ec);
    if (!BOOST_TEST(!ec && indexed.size() == 1)) {
        return boost::report_errors();
    }
    BOOST_TEST(indexed.front().length == 42 && indexed.front().name == "a\0b"sv);

    files streamed;
    be::parser_for<files> p(be::parse_options(), &streamed);
    for (std::size_t i = 0; i < wire.size(); ++i) {
        char const part = wire[i];
        auto const n = p.write_some(i + 1 < wire.size(), &part, 1, ec);
        if (!BOOST_TEST(!ec && n == 1)) {
            return boost::report_errors();
        }
    }
    BOOST_TEST(p.done() && streamed == indexed);
    BOOST_TEST(test_support::take(webcpp::codecs::encode(be::format(), streamed,
                                                         webcpp::codecs::tokens::return_string),
                                  ec) == wire &&
               !ec);

    std::array<char, 3> buffer{};
    be::serializer out;
    out.reset(&indexed);
    std::string encoded;
    while (!out.done()) {
        auto const run = out.read(buffer.data(), buffer.size(), ec);
        if (!BOOST_TEST(!ec && !run.empty())) {
            return boost::report_errors();
        }
        encoded.append(run);
    }
    BOOST_TEST(encoded == wire);
    auto exact = be::views::parse_view(be::as_bytes("i18446744073709551616e"));
    if (BOOST_TEST(exact.has_value())) {
        auto const n = exact->root().try_to_number<std::uint64_t>();
        BOOST_TEST(!n && n.error() == be::errc::integer_overflow);
        BOOST_TEST(exact->root().get_integer() == "18446744073709551616");
    }
    return boost::report_errors();
}
