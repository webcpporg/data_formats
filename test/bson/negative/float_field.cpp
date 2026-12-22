// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: BSON has no 32-bit float, so a float field has no exact mapping.
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <boost/describe.hpp>

struct sample {
    float ratio;
};
BOOST_DESCRIBE_STRUCT(sample, (), (ratio))

int main() {
    auto out = webcpp::codecs::encode(webcpp::data_formats::bson::format(), sample{1.5f});
    return out ? 0 : 1;
}
