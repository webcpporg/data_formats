// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a char is a text unit, not an integer, so it has no exact BSON
// mapping; text is std::string.
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <boost/describe.hpp>

struct sample {
    char letter;
};
BOOST_DESCRIBE_STRUCT(sample, (), (letter))

int main() {
    auto out = webcpp::codecs::encode(webcpp::data_formats::bson::format(), sample{'a'});
    return out ? 0 : 1;
}
