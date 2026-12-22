// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: CSV fields are text; a binary member has no CSV form.
#include <webcpp/data_formats/csv/codecs.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <string_view>
#include <vector>

struct blob {
    std::vector<std::byte> payload;
};
BOOST_DESCRIBE_STRUCT(blob, (), (payload))

int main() {
    std::vector<blob> out;
    auto const status = webcpp::codecs::decode_into(webcpp::data_formats::csv::format(),
                                                    std::string_view("payload\r\nx\r\n"), out);
    return status ? 0 : 1;
}
