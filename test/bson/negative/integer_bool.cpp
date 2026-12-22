// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a boolean is its own BSON type, never an integer conversion.
#include <webcpp/data_formats/bson/views.hpp>

void reject(webcpp::data_formats::bson::views::value_view v) {
    (void)v.to_integer<bool>();
}

int main() {
    return 0;
}
