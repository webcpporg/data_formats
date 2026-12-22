// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <map>
#include <print>
#include <string>

namespace mp = webcpp::data_formats::message_pack;
namespace codecs = webcpp::codecs;

namespace {

struct point {
    std::map<std::string, std::string> labels;
    std::int32_t x{};
    std::int32_t y{};
};
BOOST_DESCRIBE_STRUCT(point, (), (labels, x, y))

}  // namespace

int main() {
    point const p{.labels = {{"color", "red"}, {"shape", "dot"}}, .x = 3, .y = -4};
    // The exact size first, then the bytes, then the value back.
    std::println("size {}", codecs::encoded_size(mp::formats::message_pack, p));
    auto const bytes = codecs::encode(mp::formats::message_pack, p);
    if (!bytes) {
        return 1;
    }
    for (auto const b : *bytes) {
        std::print("{:02x}", b);
    }
    std::println("");
    auto const back = codecs::decode<point>(mp::formats::message_pack, *bytes);
    if (!back) {
        return 2;
    }
    std::println("x={} y={} color={}", back->x, back->y, back->labels.at("color"));

    // A configured format: keys ordered by their encodings, shorter keys first.
    mp::formats::message_pack_t format{};
    format.writing.profile = mp::encoding_profile::deterministic;
    auto const sorted = codecs::encode(format, p);
    for (auto const b : *sorted) {
        std::print("{:02x}", b);
    }
    std::println("");
    return 0;
}

// end::program[]
