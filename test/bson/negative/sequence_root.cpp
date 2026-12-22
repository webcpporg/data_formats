// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a BSON root is always a document, so a sequence cannot be
// serialized alone.
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <cstdint>
#include <vector>

int main() {
    auto out = webcpp::codecs::encode(webcpp::data_formats::bson::format(),
                                      std::vector<std::int32_t>{1, 2});
    return out ? 0 : 1;
}
