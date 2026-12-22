// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/cbor/view.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>

int main() {
    namespace cbor = webcpp::data_formats::cbor;
    // The byte string has an indefinite length and three chunks, one empty.
    constexpr std::array<std::uint8_t, 9> input{0x5f, 0x42, 2, 4, 0x40, 0x42, 6, 8, 0xff};
    auto const document = cbor::views::read(input);
    if (!document) {
        return 1;
    }
    auto const samples = document->root().as_bytes();
    if (!samples) {
        return 1;
    }
    unsigned total = 0;
    std::size_t count = 0;
    for (auto chunk : samples->chunks()) {
        if (!chunk) {
            return 1;
        }
        for (auto const sample : *chunk) {
            total += sample;
            ++count;
        }
    }
    std::cout << count << " samples, sum " << total << '\n';
}

// end::program[]
