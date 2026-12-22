// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a temporary owning byte vector cannot back a borrowed view.
#include <webcpp/data_formats/message_pack/views.hpp>

#include <cstddef>
#include <vector>

int main() {
    auto result = webcpp::data_formats::message_pack::views::parse_view(
        std::vector<std::byte>{std::byte{0xc0}});
    return result ? 0 : 1;
}
