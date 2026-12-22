// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: The integer accessor never converts to a floating type.
#include <webcpp/data_formats/csv/views/field.hpp>

void reject(webcpp::data_formats::csv::views::field_view f) {
    (void)f.try_to_integer<double>();
}

int main() {
    return 0;
}
