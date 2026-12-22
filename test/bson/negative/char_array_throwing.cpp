// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: decoding a new BSON value also requires a counted input.
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <map>
#include <string>

int main() {
    using record = std::map<std::string, int>;
    auto const out = webcpp::codecs::decode<record>(webcpp::data_formats::bson::format(),
                                                    "\x05\x00\x00\x00\x00");
    return out ? 0 : 1;
}
