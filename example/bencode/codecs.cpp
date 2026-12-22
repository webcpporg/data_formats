// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <iostream>
#include <string>

namespace {

struct entry {
    std::string name;
    std::uint64_t length;
    bool operator==(entry const&) const = default;
};

BOOST_DESCRIBE_STRUCT(entry, (), (name, length))

}  // namespace

int main() {
    namespace be = webcpp::data_formats::bencode;
    namespace codecs = webcpp::codecs;
    entry const source{.name = std::string("a\0b", 3), .length = 42};
    auto bytes = codecs::encode(be::format(), source);
    if (!bytes || bytes->size() != codecs::encoded_size(be::format(), source)) {
        return 1;
    }
    auto restored = codecs::decode<entry>(be::format(), *bytes);
    if (!restored || *restored != source) {
        return 1;
    }
    std::cout << "Name bytes " << restored->name.size() << '\n';
    std::cout << "File length " << restored->length << '\n';
}

// end::program[]
