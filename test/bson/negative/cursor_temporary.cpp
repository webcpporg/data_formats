// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a cursor borrows its input, so a temporary owning vector is refused.
#include <webcpp/data_formats/bson/cursor.hpp>

#include <cstddef>
#include <vector>

int main() {
    boost::system::error_code ec;
    webcpp::data_formats::bson::cursor c(std::vector<std::byte>{}, ec);
    return c.done() ? 0 : 1;
}
