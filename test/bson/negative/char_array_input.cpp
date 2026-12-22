// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a character array would be measured up to its first zero byte, and
// every BSON length holds zero bytes; pass a counted view instead.
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <map>
#include <string>

int main() {
    std::map<std::string, int> out;
    (void)webcpp::codecs::decode_into(webcpp::data_formats::bson::format(), "\x05\x00\x00\x00\x00",
                                      out);
    return out.empty() ? 0 : 1;
}
