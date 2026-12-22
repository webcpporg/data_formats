// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/views.hpp>

// reason: a borrowed dictionary key cannot be mutated through an iterator.
void change(webcpp::data_formats::bencode::views::object_view object) {
    (*object.begin()).first[0] = std::byte{0};
}
