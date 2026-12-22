// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv.hpp>

#include <array>
#include <iostream>
#include <string>
#include <string_view>

int main() {
    namespace csv = webcpp::data_formats::csv;
    // Three fields: a, b,b and c"d.
    std::string const input = "a,\"b,b\",\"c\"\"d\"\r\n";
    auto doc = csv::parse_view(input);
    if (!doc) {
        return 1;
    }
    std::array<char, 16> scratch{};
    for (auto const field : doc->rows()[0]) {
        // The raw slice keeps the quotes; the value is unescaped.
        std::cout << field.encoded_bytes() << " at " << field.offset() << " -> ";
        if (auto const whole = field.contiguous()) {
            std::cout << *whole << " (one slice)\n";
            continue;
        }
        // A doubled quote splits the value into pieces of the input.
        for (auto const piece : field.chunks()) {
            std::cout << '[' << piece << ']';
        }
        auto const value = field.value(scratch);
        if (!value) {
            return 1;
        }
        std::cout << " = " << *value << " (copied)\n";
    }

    // The encoder quotes exactly when a reader needs it and never rewrites values.
    std::string out;
    csv::string_sink sink(out);
    csv::encoder writer(sink);
    if (!writer.begin_table() || !writer.row({"plain", "a,b", "say \"hi\""}) ||
        !writer.row({"two\r\nlines", " padded ", "=1+2"}) || !writer.end_table()) {
        return 1;
    }
    for (char const c : out) {
        std::cout << (c == '\r' ? std::string_view("\\r") : std::string_view(&c, 1));
    }
}

// end::program[]
