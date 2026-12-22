// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <cstdint>
#include <string>
#include <string_view>

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

int main() {
    // The last two seeds hold a redundant length zero and a sequence of roots.
    for (std::string wire : {
             "d4:infod1:ali0ei-12e3:abceee",
             "0:",
             "le",
             "de",
             "i18446744073709551616e",
             "d0:0:1:xlee",
             "d1:a02:xye",
             "i1e0:lede",
         }) {
        auto const feed = [&](std::size_t n) {
            LLVMFuzzerTestOneInput(reinterpret_cast<std::uint8_t const*>(wire.data()), n);
        };
        for (std::size_t n = 0; n <= wire.size(); ++n) {
            feed(n);
        }
        for (char& ch : wire) {
            auto const old = ch;
            for (int value = 0; value != 256; ++value) {
                ch = static_cast<char>(value);
                feed(wire.size());
            }
            ch = old;
        }
    }
}
