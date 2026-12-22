// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a multimap could hold the same key twice and could not report a
// repeated key on input, so it is never a destination.
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <map>
#include <string>
#include <string_view>

int main() {
    std::multimap<std::string, int> out;
    auto const status = webcpp::codecs::decode_into(webcpp::data_formats::ubjson::format(),
                                                    std::string_view{}, out);
    return status ? 0 : 1;
}
