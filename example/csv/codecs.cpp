// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv/codecs.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
struct reading {
    std::string station;
    double celsius{};
    bool valid{};
    bool operator==(reading const&) const = default;
};
BOOST_DESCRIBE_STRUCT(reading, (), (station, celsius, valid))
}  // namespace

int main() {
    namespace csv = webcpp::data_formats::csv;
    namespace codecs = webcpp::codecs;
    // A bool has no CSV spelling until the application chooses one.
    csv::format fmt;
    fmt.write.booleans = {.true_text = "yes", .false_text = "no"};
    fmt.read.booleans = fmt.write.booleans;

    std::vector<reading> const readings{
        {.station = "north", .celsius = -1.5, .valid = true},
        {.station = "south", .celsius = 0.1, .valid = false},
    };
    auto const text = codecs::encode(fmt, readings);
    if (!text || text->size() != codecs::encoded_size(fmt, readings)) {
        return 1;
    }
    auto const back = codecs::decode<std::vector<reading>>(fmt, *text);
    if (!back || *back != readings) {
        return 1;
    }
    std::cout << text->size() << " characters, " << back->size() << " readings\n";
    std::cout << back->front().station << ' ' << back->front().celsius << '\n';
}

// end::program[]
