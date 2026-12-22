// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A record nested inside a row has no table shape (unsupported_shape).
#include <webcpp/data_formats/csv.hpp>

#include <boost/describe.hpp>

#include <string>
#include <vector>

struct inner {
    std::string value;
};
BOOST_DESCRIBE_STRUCT(inner, (), (value))

struct outer {
    std::string name;
    inner nested;
};
BOOST_DESCRIBE_STRUCT(outer, (), (name, nested))

int main() {
    std::vector<outer> rows;
    webcpp::data_formats::csv::serializer sr;
    sr.reset(&rows);
    return sr.done() ? 0 : 1;
}
