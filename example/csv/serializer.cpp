// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv/serializer.hpp>
#include <webcpp/wire/names.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {
struct book {
    std::string title;
    int copies{};
};
BOOST_DESCRIBE_STRUCT(book, (), (title, copies))
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&book::copies> = "in_stock";

int main() {
    namespace csv = webcpp::data_formats::csv;
    std::vector<book> const books{
        {.title = "Roads, Rivers", .copies = 4},
        {.title = "The \"Next\" Stop", .copies = 2},
    };
    csv::write_options options;
    options.encoding.dialect.breaks = csv::line_breaks::crlf_or_lf;
    options.encoding.terminator = csv::line_break::lf;
    csv::serializer writer;
    writer.reset(&books, options);

    std::array<char, 3> buffer{};
    boost::system::error_code ec;
    while (!writer.done()) {
        auto const part = writer.read(buffer.data(), buffer.size(), ec);
        if (ec) {
            return 1;
        }
        // Consume this view before the next read reuses the buffer.
        std::cout << part;
        if (!std::cout) {
            return 2;
        }
    }
}

// end::program[]
