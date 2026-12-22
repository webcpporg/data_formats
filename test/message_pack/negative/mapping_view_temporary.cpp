// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: projection needs a value of a live document, never of a temporary one.
#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <cstddef>
#include <vector>

int main() {
    std::vector<std::byte> const input{std::byte{0x01}};
    int out = 0;
    boost::system::error_code ec;
    webcpp::data_formats::message_pack::adapters::project(
        webcpp::data_formats::message_pack::parse_view(input).value().root(), out, ec);
    return out;
}
