// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <algorithm>
#include <iostream>
#include <vector>

int main() {
    namespace codecs = webcpp::codecs;
    namespace ub = webcpp::data_formats::ubjson;
    std::vector<double> const samples{5.25, -2.5, 9.75, 6.0};
    auto const bytes = codecs::encode(ub::format(), samples);
    if (!bytes) {
        return 1;
    }
    auto const restored = codecs::decode<std::vector<double>>(ub::format(), *bytes);
    if (!restored || restored->empty()) {
        return 1;
    }
    auto const [low, high] = std::ranges::minmax(*restored);
    std::cout << "Temperature range " << low << " to " << high << '\n';
}

// end::program[]
