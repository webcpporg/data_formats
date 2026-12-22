// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// A deterministic replay of the encoder fuzz target: hand-written programs
// with every prefix, then programs drawn from a recorded seed.

#include <cstdint>
#include <vector>

// libFuzzer calls the target by this name.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

int main() {
    std::vector<std::vector<std::uint8_t>> programs{
        // map of one pair, closed; then the same under the deterministic profile.
        {0x00, 1, 0, 14, 1, 0, 8, 1, 0x61, 1, 0, 0, 1, 0, 17},
        {0x01, 1, 0, 14, 2, 1, 0, 8, 1, 0x62, 1, 0, 0, 1, 0, 8, 1, 0x61, 1, 0, 0, 1, 0, 17},
        // too many members, an end in the wrong container, a second root.
        {0x00, 1, 0, 13, 1, 1, 0, 0, 1, 0, 0, 1, 0, 17, 1, 0, 0},
        // streamed str and payload overflow.
        {0x04, 1, 0, 18, 3, 1, 0, 20, 2, 0xc3, 0xa9, 1, 0, 20, 1, 0x61, 1, 0, 20, 1, 0x62},
        // compatibility mode bin, deep nesting, reset between roots.
        {0x12, 1, 0, 10, 2, 1, 2, 31, 1, 0, 13, 1, 1, 0, 13, 1, 1, 0, 13, 1, 1, 0, 0},
        // timestamps of every layout, opaque and validated.
        {
            0x08, 1,    0, 13, 4,  1,    0, 12, 8, 0x80, 0, 0, 0, 0,  0,    0, 0, 0x3b, 0x9a,
            0xc9, 0xff, 1, 0,  11, 0xff, 3, 1,  1, 2,    3, 1, 0, 19, 0xff, 4, 1, 0,    0,
        },
    };
    std::uint64_t state = 0x656e636f646572ULL;
    auto const next = [&] {
        auto z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30u)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27u)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31u);
    };
    for (int i = 0; i < 20000; ++i) {
        std::vector<std::uint8_t> p(1 + (next() % 96));
        for (auto& b : p) {
            b = static_cast<std::uint8_t>(next());
        }
        programs.push_back(p);
    }
    for (auto const& p : programs) {
        for (std::size_t n = 0; n <= p.size(); ++n) {
            LLVMFuzzerTestOneInput(p.data(), n);
        }
    }
    return 0;
}
