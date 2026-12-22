// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a cursor cannot borrow the bytes of a temporary owning vector.
#include <webcpp/data_formats/ubjson/cursor.hpp>

#include <cstddef>
#include <vector>

int main() {
    webcpp::data_formats::ubjson::cursor c(std::vector<std::byte>{std::byte{0x5a}});
    return c.done();
}
