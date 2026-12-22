// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/views.hpp>

// reason: boolean encodings require an application-level convention.
void reject(webcpp::data_formats::bencode::views::value_view v) {
    (void)v.try_to_number<bool>();
}
