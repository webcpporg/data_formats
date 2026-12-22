// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a cursor's events borrow its input, which a temporary vector cannot provide.
#include <webcpp/data_formats/message_pack/cursor.hpp>

#include <cstddef>
#include <vector>

int main() {
    webcpp::data_formats::message_pack::cursor c(std::vector<std::byte>{std::byte{0xc0}});
    return c.done() ? 0 : 1;
}
