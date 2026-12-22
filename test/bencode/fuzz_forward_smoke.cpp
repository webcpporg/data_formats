// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

namespace {
void feed(std::vector<std::uint8_t> const& program, std::size_t n) {
    LLVMFuzzerTestOneInput(program.data(), n);
}
}  // namespace

int main() {
    // Seeded random programs, seed 0xb0de5eed.
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp): reproducible
    std::mt19937_64 rng(0xb0de5eed);
    for (int n = 0; n != 2000; ++n) {
        std::vector<std::uint8_t> program(1 + (rng() % 48));
        for (auto& op : program) {
            op = static_cast<std::uint8_t>(rng());
        }
        feed(program, program.size());
    }
    // Programs that form documents, then every prefix and every single-byte
    // replacement: { "a": 41, "b": ["ab", -1, 2^64] }; text keys with a
    // refused null; nesting beyond max_depth 3; a 8-byte output buffer.
    for (std::vector<std::uint8_t> program : {
             std::vector<std::uint8_t>{
                 0x00,
                 0x02,
                 0x17,
                 0x24,
                 0x37,
                 0x00,
                 0x27,
                 0x05,
                 0x36,
                 0x01,
                 0x03,
             },
             std::vector<std::uint8_t>{0x00, 0x02, 0x08, 0x58, 0x18, 0x09, 0x14, 0x03},
             std::vector<std::uint8_t>{0x83, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01},
             std::vector<std::uint8_t>{0x48, 0x00, 0x47, 0x36, 0x01},
         }) {
        for (std::size_t n = 0; n <= program.size(); ++n) {
            feed(program, n);
        }
        for (auto& op : program) {
            auto const old = op;
            for (int value = 0; value != 256; ++value) {
                op = static_cast<std::uint8_t>(value);
                feed(program, program.size());
            }
            op = old;
        }
    }
}
