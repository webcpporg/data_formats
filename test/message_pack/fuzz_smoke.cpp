// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// A deterministic replay of the decoder fuzz target: every seed, every
// prefix of it, and every value of every single byte.

#include "support/common.hpp"

#include <cstdint>
#include <string_view>

// libFuzzer calls the target by this name.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

int main() {
    for (std::string_view const text : {
             "81 a1 61 2a",
             "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a",
             "81 a1 61 92 01 81 a1 62 c0",
             "93 cc 80 d1 ff 7f cf ff ff ff ff ff ff ff ff",
             "92 ca 7f 80 00 01 cb 7f f0 00 00 00 00 00 01",
             "93 d9 03 61 62 63 c5 00 02 aa bb c7 02 05 cc dd",
             "d7 ff a1 dc d7 c8 5a 4a f6 a5",
             "c7 0c ff 1d cd 65 00 ff ff ff ff ff ff ff ff",
             "82 91 c0 81 01 02 c4 02 aa bb 93 90 80 a0",
             "dc 00 02 de 00 01 c3 c2 da 00 02 c2 80",
             "df 00 00 00 01 d4 01 aa d8 7f 00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f",
             "c0",
         }) {
        auto wire = test::hex(text);
        auto const feed = [&](std::size_t n) {
            LLVMFuzzerTestOneInput(reinterpret_cast<std::uint8_t const*>(wire.data()), n);
        };
        for (std::size_t n = 0; n <= wire.size(); ++n) {
            feed(n);
        }
        for (auto& b : wire) {
            auto const old = b;
            for (unsigned value = 0; value != 256; ++value) {
                b = static_cast<std::byte>(value);
                feed(wire.size());
            }
            b = old;
        }
    }
    return 0;
}
