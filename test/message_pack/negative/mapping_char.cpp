// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a char member is neither text nor a number, so the record has no mapping.
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <boost/describe.hpp>

struct letter {
    char value;
};
BOOST_DESCRIBE_STRUCT(letter, (), (value))

int main() {
    letter out{};
    auto const status =
        webcpp::codecs::decode_into(webcpp::data_formats::message_pack::formats::message_pack,
                                    webcpp::data_formats::message_pack::byte_view{}, out);
    return status ? 0 : 1;
}
