// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a character is not an integer; C is written with character().
#include <webcpp/data_formats/ubjson/encoder.hpp>

#include <string>

int main() {
    std::string out;
    webcpp::data_formats::ubjson::encoder<webcpp::data_formats::ubjson::append_sink<std::string>> e{
        webcpp::data_formats::ubjson::append_sink<std::string>(out)};
    (void)e.integer('a');
    return 0;
}
