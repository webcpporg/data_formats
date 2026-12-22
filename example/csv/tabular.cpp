// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv/codecs.hpp>

#include <boost/describe.hpp>

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {
struct parcel {
    std::string code;
    std::string label;
};
BOOST_DESCRIBE_STRUCT(parcel, (), (code, label))
}  // namespace

int main() {
    namespace codecs = webcpp::codecs;
    webcpp::data_formats::csv::format format;
    format.read.parsing.dialect.delimiter = '\t';
    format.write.encoding.dialect.delimiter = '\t';
    constexpr std::string_view text = "code\tlabel\r\n007\t\"box\tblue\"\r\n";
    auto const parcels = codecs::decode<std::vector<parcel>>(format, text);
    if (!parcels || parcels->size() != 1) {
        return 1;
    }
    auto const exported = codecs::encode(format, *parcels);
    if (!exported || *exported != text) {
        return 1;
    }
    std::cout << "Parcel " << parcels->front().code << " kept its quoted label\n";
}

// end::program[]
