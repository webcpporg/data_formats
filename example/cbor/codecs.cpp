// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <iostream>
#include <webcpp/data_formats/cbor/adapters/boost_json.hpp>
#include <webcpp/data_formats/cbor/config.hpp>

// tag::program[]
int main() {
    namespace cbor = webcpp::data_formats::cbor;
    namespace codecs = webcpp::codecs;
    boost::json::value const value = boost::json::object{{"answer", 42}};
    auto bytes = codecs::encode(cbor::format(), value);
    if (!bytes) {
        return 1;
    }
    auto restored = codecs::decode<boost::json::value>(cbor::format(), *bytes);
    if (!restored || !restored->is_object()) {
        return 1;
    }
    auto const* answer = restored->as_object().if_contains("answer");
    if (answer == nullptr || !answer->is_uint64()) {
        return 1;
    }
    std::cout << "encoded bytes: " << bytes->size() << '\n';
    std::cout << "answer: " << answer->as_uint64() << '\n';
    return 0;
}

// end::program[]
