// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A cursor borrows its input, so a temporary owning byte vector cannot back it.
#include <webcpp/data_formats/bencode/cursor.hpp>

#include <cstddef>
#include <vector>

int main() {
    webcpp::data_formats::bencode::cursor events(std::vector<std::byte>{});
    return events.done();
}
