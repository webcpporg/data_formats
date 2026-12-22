// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A temporary owning string cannot back a borrowed index.
#include <webcpp/data_formats/csv/views.hpp>

#include <string>

int main() {
    auto result = webcpp::data_formats::csv::parse_view(std::string("a,b"));
    return !result;
}
