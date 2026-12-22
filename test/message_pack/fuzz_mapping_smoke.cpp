// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// A deterministic replay of the mapping fuzz target: valid encodings of the
// probe type and the shared fixtures, every prefix of each, and every value
// of every single byte.

#include <webcpp/data_formats/message_pack/codecs.hpp>
#include "../support/result.hpp"

#include "support/common.hpp"
#include "support/probe.hpp"

#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <bit>
#include <cstdint>
#include <vector>

// libFuzzer calls the target by this name.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

int main() {
    namespace mp = webcpp::data_formats::message_pack;
    using model::probe;
    probe full{};
    full.files = {{.name = "a", .size = 1}, {.name = "\xc3\xa9", .size = 300}};
    full.tags = {{"k", "v"}, {"", "x"}};
    full.blobs = {{-1, {std::byte{0}, std::byte{0xff}}}, {70000, {}}};
    full.numbers = {0.5, -0.0, std::bit_cast<double>(0x7ff0000000000001ULL)};
    full.ratio = std::bit_cast<float>(0x7f800001u);
    full.flag = true;
    full.at = {.seconds = -1, .nanoseconds = 500000000};
    full.tiny = -128;
    boost::system::error_code ec;
    std::vector<test::bytes> seeds{
        test_support::take(webcpp::codecs::encode(mp::formats::message_pack_t(), full), ec),
        test_support::take(webcpp::codecs::encode(mp::formats::message_pack_t(), probe()), ec),
        test::hex(model::manifest_hex),
        test::hex("81 a1 61 2a"),
        test::hex("88 a5 66 69 6c 65 73 90 a4 74 61 67 73 80 a5 62 6c 6f 62 73 "
                  "80 a7 6e 75 6d 62 65 72 73 90"),
    };
    for (auto& wire : seeds) {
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
    return ec ? 1 : 0;
}
