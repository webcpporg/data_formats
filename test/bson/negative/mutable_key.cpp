// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a borrowed member key cannot be changed through a view iterator.
#include <webcpp/data_formats/bson/views.hpp>

void change(webcpp::data_formats::bson::views::object_view members) {
    (*members.begin()).first[0] = 'x';
}

int main() {
    return 0;
}
