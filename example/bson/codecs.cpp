// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bson/codecs.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <print>
#include <string>

namespace {

struct entry {
    std::string name;
    std::int64_t length{};
    bool operator==(entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(entry, (), (name, length))

}  // namespace

int main() {
    namespace bson = webcpp::data_formats::bson;
    namespace codecs = webcpp::codecs;
    entry const source{.name = "demo", .length = 42};
    auto bytes = codecs::encode(bson::format(), source);
    if (!bytes || bytes->size() != codecs::encoded_size(bson::format(), source)) {
        return 1;
    }
    std::print("{} bytes:", bytes->size());
    for (auto const b : *bytes) {
        std::print(" {:02x}", b);
    }
    std::println("");
    auto restored = codecs::decode<entry>(bson::format(), *bytes);
    if (!restored || *restored != source) {
        return 2;
    }
    std::println("name {}, length {}", restored->name, restored->length);
    bytes->push_back(0);
    auto const trailing = codecs::decode<entry>(bson::format(), *bytes);
    std::println("with a trailing byte: {}", trailing.error().message());
}

// end::program[]
