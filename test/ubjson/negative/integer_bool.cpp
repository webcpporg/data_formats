// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a boolean is not an integer destination; T and F are read with as_bool.
#include <webcpp/data_formats/ubjson/views.hpp>

void reject(webcpp::data_formats::ubjson::views::value_view v) {
    (void)v.as_integer<bool>();
}

int main() {
    return 0;
}
