// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <array>
#include <cstdint>
#include <iostream>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/view.hpp>

// tag::program[]
int main() {
    namespace cbor = webcpp::data_formats::cbor;
    const std::array<std::uint8_t, 3> input{0x82, 0x01, 0x18};
    auto document = cbor::views::read(input);
    if (!document) {
        return 1;
    }
    auto array = document->root().as_array();
    if (!array) {
        return 1;
    }
    for (auto element : *array) {
        if (!element) {
            auto const& error = element.error();
            if (!error.offset) {
                return 1;
            }
            std::cout << "error at byte " << *error.offset << '\n';
            return error.code == cbor::errc::unexpected_eof ? 0 : 1;
        }
        auto number = element->as_uint64();
        if (!number) {
            return 1;
        }
        std::cout << "value: " << *number << '\n';
    }
    return 1;
}

// end::program[]
