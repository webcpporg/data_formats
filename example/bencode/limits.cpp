// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/views.hpp>

#include <iostream>

int main() {
    namespace be = webcpp::data_formats::bencode;
    auto const input = be::as_bytes("d5:filesl5:a.bin5:b.binee");
    be::parse_options options;
    options.limits.max_depth = 1;
    auto const refused = be::views::parse_view(input, options);
    if (refused || refused.error().code != be::errc::depth_limit_exceeded) {
        return 1;
    }
    std::cout << "Nesting limit reached at byte " << refused.error().offset.value << '\n';
    options.limits.max_depth = 2;
    options.limits.max_tokens = 5;
    auto const checked = be::views::parse_view(input, options);
    if (!checked) {
        return 1;
    }
    std::cout << "Accepted the dictionary and its list\n";
}

// end::program[]
