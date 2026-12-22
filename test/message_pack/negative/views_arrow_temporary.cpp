// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a temporary result cannot lend its document through the arrow operator.
#include <webcpp/data_formats/message_pack/views.hpp>

#include <cstddef>
#include <vector>

int main() {
    std::vector<std::byte> const input{std::byte{0x92}, std::byte{0x01}, std::byte{0x02}};
    auto root = webcpp::data_formats::message_pack::parse_view(input)->root();
    return root.is_array() ? 0 : 1;
}
