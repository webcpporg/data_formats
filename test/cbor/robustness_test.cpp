// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <boost/core/lightweight_test.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include "corpus_data.hpp"
#include "fuzz_support.hpp"
#include "test_trace.hpp"

// Fixed-seed mutations exercise malformed lengths, framing, UTF-8 and state transitions.
int main() {
    // Scenario: malformed and mutated input cannot make bounded readers disagree.
    // Given source-pinned bytes, deterministic mutations and seeded random buffers.
    // When validation, cursor and incremental parsing inspect the same bounded input.
    // Then acceptance agrees and traversal terminates within the selected limits.

    std::size_t cases = 0;
    for (auto const& fixture : corpus::cases) {
        auto input = corpus::unhex(fixture.hex);
        corpus::check_input(input);
        ++cases;
        for (std::size_t index = 0; index < input.size(); ++index) {
            if (index >= 8 && index + 2 < input.size()) {
                continue;
            }
            for (unsigned bit = 0; bit < 8; ++bit) {
                input[index] ^= static_cast<std::uint8_t>(1U << bit);
                corpus::check_input(input);
                ++cases;
                input[index] ^= static_cast<std::uint8_t>(1U << bit);
            }
        }
        input.push_back(0);
        corpus::check_input(input);
        ++cases;
    }
    std::uint32_t state = 0x5a17c0b0;
    for (unsigned sample = 0; sample < 10000; ++sample) {
        std::array<std::uint8_t, 64> bytes{};
        for (auto& byte : bytes) {
            state ^= state << 13U;
            state ^= state >> 17U;
            state ^= state << 5U;
            byte = static_cast<std::uint8_t>(state);
        }
        corpus::check_input(webcpp::data_formats::cbor::bytes_view(bytes).first(sample % 65));
        ++cases;
    }
    BOOST_TEST(cases > 20000U);
    return boost::report_errors();
}
