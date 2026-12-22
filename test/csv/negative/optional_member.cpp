// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: CSV has no null: an optional member has no field form.
#include <webcpp/data_formats/csv/codecs.hpp>

#include <boost/describe.hpp>

#include <optional>
#include <string>
#include <string_view>

struct maybe {
    std::optional<std::string> value;
};
BOOST_DESCRIBE_STRUCT(maybe, (), (value))

int main() {
    maybe out;
    auto const status = webcpp::codecs::decode_into(webcpp::data_formats::csv::format(),
                                                    std::string_view("value\r\n\r\n"), out);
    return status ? 0 : 1;
}
