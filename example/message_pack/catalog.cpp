// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
struct book {
    std::string title;
    std::uint32_t cents{};
};
BOOST_DESCRIBE_STRUCT(book, (), (title, cents))
}  // namespace

int main() {
    namespace codecs = webcpp::codecs;
    auto const format = webcpp::data_formats::message_pack::formats::message_pack;
    std::vector<book> const books{
        {.title = "Tides", .cents = 1250},
        {.title = "Birds", .cents = 975},
    };
    auto const packet = codecs::encode(format, books);
    if (!packet) {
        return 1;
    }
    std::vector<book> page;
    page.reserve(16);
    if (!codecs::decode_into(format, *packet, page)) {
        return 1;
    }
    for (auto const& item : page) {
        if (item.cents < 1000) {
            std::cout << item.title << " costs " << item.cents << " cents\n";
        }
    }
}

// end::program[]
