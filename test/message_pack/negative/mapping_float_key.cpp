// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: dynamic map keys are str or integers; a floating key has no typed mapping.
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <map>

int main() {
    std::map<double, int> out;
    auto const status =
        webcpp::codecs::decode_into(webcpp::data_formats::message_pack::formats::message_pack,
                                    webcpp::data_formats::message_pack::byte_view{}, out);
    return status ? 0 : 1;
}
