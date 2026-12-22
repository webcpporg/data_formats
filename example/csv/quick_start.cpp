// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv/codecs.hpp>

#include <webcpp/data_formats/csv.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {
struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))
}  // namespace

// Every Wire format names the member `size` "length".
template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

int main() {
    namespace csv = webcpp::data_formats::csv;
    std::vector<file_entry> const files{
        {.name = "demo", .size = 42},
        {.name = "notes, draft", .size = 7},
    };

    // A header row with the column names, then one record per element.
    boost::system::error_code ec;
    auto const text_result = webcpp::codecs::encode(csv::format(), files);
    if (!text_result) {
        return 1;
    }
    auto const& text = *text_result;
    if (ec) {
        return 1;
    }
    for (char const c : text) {
        std::cout << (c == '\r' ? std::string_view("\\r") : std::string_view(&c, 1));
    }

    // Columns map back to members by their header names.
    std::vector<file_entry> back;
    ec = webcpp::codecs::decode_into(csv::format(), text, back).error();
    if (ec) {
        return 1;
    }
    for (auto const& f : back) {
        std::cout << f.name << " has " << f.size << " bytes\n";
    }
}

// end::program[]
