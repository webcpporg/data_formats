// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <webcpp/data_formats/bencode/adapters.hpp>

#include <boost/container/vector.hpp>
#include <boost/describe.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/ordered_index.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

namespace be = webcpp::data_formats::bencode;
namespace mi = boost::multi_index;

namespace {

struct file {
    std::string name;
    std::uint64_t length{};
    bool operator==(file const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file, (), (name, length))

}  // namespace

using files = boost::container::vector<file>;
using index_type = mi::multi_index_container<
    file,
    mi::indexed_by<mi::sequenced<>, mi::ordered_unique<mi::member<file, std::string, &file::name>>,
                   mi::ordered_non_unique<mi::member<file, std::uint64_t, &file::length>>>>;

int main() {
    constexpr std::string_view wire = "ld6:lengthi42e4:name5:b.bined6:lengthi7e4:name5:a.binee";
    boost::system::error_code ec;

    // Read the complete wire directly into a Boost.Container vector.
    files direct;
    ec = webcpp::codecs::decode_into(be::format(), wire, direct).error();
    if (ec || direct.size() != 2 || direct.front().name != "b.bin") {
        return 1;
    }

    // Reuse a navigable subtree, without reading the wire a second time.
    index_type projected;
    {
        std::string const input(wire);
        auto doc = be::views::parse_view(be::as_bytes(input));
        if (!doc) {
            return 2;
        }
        be::adapters::project(doc->root(), projected, ec);
        if (ec) {
            return 3;
        }
    }
    if (!std::ranges::equal(direct, projected)) {
        return 4;
    }

    // Feed disposable buffers directly into the same destination type.
    index_type streamed;
    be::parser_for<index_type> p(be::parse_options(), &streamed);
    for (std::size_t i = 0; i != wire.size(); ++i) {
        char const c = wire[i];
        auto const n = p.write_some(i + 1 != wire.size(), &c, 1, ec);
        if (ec || n != 1) {
            return 5;
        }
    }
    if (!p.done() || !std::ranges::equal(streamed, direct)) {
        return 6;
    }

    auto const encoded_result =
        webcpp::codecs::encode(be::format(), streamed, webcpp::codecs::tokens::return_string);
    if (!encoded_result) {
        return 1;
    }
    auto const& encoded = *encoded_result;
    if (ec || encoded != wire) {
        return 7;
    }
    std::cout << encoded << '\n';

    // Only the application mutates records. Its first index retains array order.
    auto& by_name = streamed.get<1>();
    auto const pos = by_name.find("a.bin");
    if (pos == by_name.end() || !by_name.replace(pos, file{.name = "a.bin", .length = 8})) {
        return 8;
    }

    be::serializer sr;
    sr.reset(&streamed);
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): read() takes the array's capacity from its type
    char buffer[3];
    std::string result;
    while (!sr.done()) {
        auto const chunk = sr.read(buffer, ec);
        if (ec || chunk.empty()) {
            return 9;
        }
        result.append(chunk);
    }
    if (result != "ld6:lengthi42e4:name5:b.bined6:lengthi8e4:name5:a.binee") {
        return 10;
    }
    std::cout << result << '\n';
}

// end::program[]
