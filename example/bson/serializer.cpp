// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bson/adapters/parser_for.hpp>
#include <webcpp/data_formats/bson/serializer.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <print>
#include <string>
#include <vector>

namespace {
struct inventory {
    std::string depot;
    std::vector<std::int32_t> stock;
};
BOOST_DESCRIBE_STRUCT(inventory, (), (depot, stock))
}  // namespace

int main() {
    namespace bson = webcpp::data_formats::bson;
    inventory const source{.depot = "North", .stock = {3, 5, 8}};
    std::size_t planned = 0;
    bson::serializer writer;
    writer.reset(&source, {.planned_size = &planned});

    inventory received;
    bson::parser_for<inventory> reader(bson::parse_options(), &received);
    std::array<std::byte, 3> buffer{};
    boost::system::error_code ec;
    std::size_t sent = 0;
    while (!writer.done()) {
        auto const part = writer.read(buffer, ec);
        if (ec) {
            return 1;
        }
        // The first read plans the document and its nested array.
        if (sent == 0) {
            std::println("Planned {} bytes", planned);
        }
        auto const used = reader.write_some(!writer.done(), part, ec);
        if (ec || used != part.size()) {
            return 2;
        }
        sent += used;
    }
    if (sent != planned || !reader.done() || received.depot != source.depot ||
        received.stock != source.stock) {
        return 3;
    }
    std::println("Delivered {} bytes for {} with {} stock levels", sent, received.depot,
                 received.stock.size());
}

// end::program[]
