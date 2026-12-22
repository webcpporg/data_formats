// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bson/codecs.hpp>
#include <webcpp/data_formats/bson/decimal128_text.hpp>
#include <webcpp/data_formats/bson/extended_json.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <iostream>
#include <vector>

namespace bson = webcpp::data_formats::bson;

namespace {
struct invoice {
    bson::decimal128 total;
};
BOOST_DESCRIBE_STRUCT(invoice, (), (total))
}  // namespace

int main() {
    constexpr auto source = R"({"total":{"$numberDecimal":"27.50"}})";
    std::vector<std::byte> bytes;
    bson::append_sink sink(bytes);
    bson::encoder writer(sink);
    if (!bson::adapters::write(writer, bson::extended_json{source})) {
        return 1;
    }
    auto const payment = webcpp::codecs::decode<invoice>(bson::format(), bytes);
    if (!payment) {
        return 1;
    }
    std::cout << "Total due " << bson::format_decimal128(payment->total) << '\n';
}

// end::program[]
