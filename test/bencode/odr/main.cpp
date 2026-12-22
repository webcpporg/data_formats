// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Two translation units include the same old-style field name specialization
// and ADL cursor. Linked into one program they must agree on every byte and
// share one definition of each inline variable.

#include "model.hpp"

#include <boost/core/lightweight_test.hpp>

int main() {
    auto const a = odr::first_unit();
    auto const b = odr::second_unit();
    BOOST_TEST_EQ(a.pieces, "ld1:ii1e10:piece hash1:aed1:ii2e10:piece hash1:bee");
    BOOST_TEST_EQ(a.counter, "i7e");
    BOOST_TEST(a.pieces == b.pieces && a.counter == b.counter);
    std::vector<odr::piece> const expected{{.hash = "a", .index = 1}, {.hash = "b", .index = 2}};
    BOOST_TEST(a.parsed == expected && b.parsed == expected);
    BOOST_TEST(a.read == expected && b.read == expected);
    BOOST_TEST(a.override_address == b.override_address);
    BOOST_TEST(a.layout_address == b.layout_address);
    return boost::report_errors();
}
