// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/ubjson/serializer.hpp>

#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <print>

int main() {
    namespace ubjson = webcpp::data_formats::ubjson;
    std::array<int, 3> const readings{2, 6, 10};
    ubjson::serializer writer;
    writer.reset(&readings);

    std::array<std::byte, 5> buffer{};
    boost::system::error_code ec;
    while (!writer.done()) {
        auto const part = writer.read(buffer, ec);
        if (ec) {
            return 1;
        }
        // A counted array closes without a final marker.
        if (part.empty() && !writer.done()) {
            return 2;
        }
        std::print("Read {} bytes", part.size());
        for (auto const byte : part) {
            std::print(" {:02x}", std::to_integer<unsigned>(byte));
        }
        std::println(" ({})", writer.done() ? "complete" : "more");
    }
}

// end::program[]
