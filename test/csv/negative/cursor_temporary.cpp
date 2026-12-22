// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A cursor borrows its input, so a temporary owning string is refused.
#include <webcpp/data_formats/csv/cursor.hpp>

#include <string>

int main() {
    boost::system::error_code ec;
    webcpp::data_formats::csv::cursor c(std::string("a,b"), ec);
    return c.done();
}
