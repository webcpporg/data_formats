// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Feeds the fuzz entry with every specification vector, every prefix of
// each, and deterministic single-byte mutations: every marker byte and the
// boundary values at every position, and all 256 values at every position
// of the short vectors.

#include "vectors.hpp"

#include <array>
#include <cstdint>

// LibFuzzer requires this ABI spelling.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

namespace {

using namespace test;

void feed(bytes const& in, std::size_t n, std::size_t& runs) {
    ++runs;
    LLVMFuzzerTestOneInput(reinterpret_cast<std::uint8_t const*>(in.data()), n);
}

void mutate(bytes in, std::size_t& runs) {
    for (std::size_t n = 0; n <= in.size(); ++n) {
        feed(in, n, runs);
    }
    static constexpr std::array<std::uint8_t, 26> interesting{
        0x00, 0x01, 0x7f, 0x80, 0xfe, 0xff, 0x5a, 0x4e, 0x54, 0x46, 0x69, 0x55, 0x49,
        0x6c, 0x4c, 0x64, 0x44, 0x48, 0x43, 0x53, 0x5b, 0x5d, 0x7b, 0x7d, 0x24, 0x23,
    };
    for (auto& b : in) {
        auto const old = b;
        if (in.size() <= 12) {
            for (int v = 0; v < 256; ++v) {
                b = static_cast<std::byte>(v);
                feed(in, in.size(), runs);
            }
        } else {
            for (auto const v : interesting) {
                b = static_cast<std::byte>(v);
                feed(in, in.size(), runs);
            }
        }
        b = old;
    }
}

}  // namespace

int main() {
    std::size_t runs = 0;
    for (auto const& c : valid_cases()) {
        mutate(hex(c.input), runs);
    }
    for (auto const& c : invalid_cases()) {
        mutate(hex(c.input), runs);
    }
    BOOST_TEST(runs > 50000);
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
