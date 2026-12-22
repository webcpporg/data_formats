// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: The encoder writes only through a byte sink.
#include <webcpp/data_formats/csv/encoder.hpp>

#include <string>

int main() {
    std::string out;
    webcpp::data_formats::csv::encoder<std::string> e(out);
    return e.done();
}
