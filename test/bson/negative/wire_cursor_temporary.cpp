// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: the Wire cursor borrows its input like the native cursor, so a
// temporary owning vector is refused.
#include <webcpp/data_formats/bson/wire_cursor.hpp>

#include <cstddef>
#include <vector>

int main() {
    boost::system::error_code ec;
    webcpp::data_formats::bson::wire_cursor c(std::vector<std::byte>{}, ec);
    return c.done() ? 0 : 1;
}
