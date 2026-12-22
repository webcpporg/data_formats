// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// A multimap cannot report a duplicate key, so it is not a destination.

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>

#include <map>
#include <string>

int main() {
    std::multimap<std::string, int> out;
    webcpp::data_formats::cbor::adapters::typed_reader<std::multimap<std::string, int>> reader(out);
    return reader.done() ? 0 : 1;
}
