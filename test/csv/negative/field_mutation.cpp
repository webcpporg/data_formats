// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A field view borrows read-only input; its bytes cannot be changed.
#include <webcpp/data_formats/csv/views/field.hpp>

void change(webcpp::data_formats::csv::views::field_view f) {
    f.encoded_bytes()[0] = 'x';
}

int main() {
    return 0;
}
