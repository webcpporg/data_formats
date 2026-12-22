// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <boost/core/lightweight_test.hpp>
#include <webcpp/data_formats/cbor.hpp>

int main() {
    // Scenario: the core convenience header exposes independent view and encoder APIs.
    // Given an integer header whose additional argument byte is absent.
    const std::array<std::uint8_t, 1> input{0x18};
    // When the root requires a missing additional byte.
    auto const item = webcpp::data_formats::cbor::views::read(input);
    // Then the public result reports truncation instead of publishing a root.
    BOOST_TEST(!item);
    return boost::report_errors();
}
