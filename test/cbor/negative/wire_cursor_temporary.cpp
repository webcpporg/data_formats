// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// A Wire cursor borrows its input and its events borrow payload, so binding
// a temporary owning range is refused.

#include <webcpp/data_formats/cbor/adapters/wire/cursor.hpp>

#include <boost/system/error_code.hpp>

#include <cstdint>
#include <vector>

int main() {
    boost::system::error_code ec;
    webcpp::data_formats::cbor::adapters::wire_cursor cursor(std::vector<std::uint8_t>{0x01}, ec);
    return cursor.done() ? 0 : 1;
}
