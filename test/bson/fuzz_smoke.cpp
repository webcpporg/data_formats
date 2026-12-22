// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Deterministic smoke run of the fuzz entry: every fixture, every prefix of
// it, and every single-byte replacement at every position.

#include "fixtures.hpp"

#include <cstddef>
#include <cstdint>
#include <print>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

int main() {
    using namespace webcpp::test;
    std::vector<bytes> seeds = valid_fixtures();
    for (auto const& b : broken_fixtures()) {
        seeds.push_back(b.input);
    }
    std::size_t runs = 0;
    auto const feed = [&](bytes const& b, std::size_t n) {
        LLVMFuzzerTestOneInput(reinterpret_cast<std::uint8_t const*>(b.data()), n);
        ++runs;
    };
    for (auto seed : seeds) {
        for (std::size_t n = 0; n <= seed.size(); ++n) {
            feed(seed, n);
        }
        for (auto& b : seed) {
            auto const old = b;
            for (unsigned v = 0; v < 256; ++v) {
                b = static_cast<std::byte>(v);
                feed(seed, seed.size());
            }
            b = old;
        }
    }
    std::println("fuzz smoke: {} inputs", runs);
    return 0;
}
