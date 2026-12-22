// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: under the default text policy a record name must be UTF-8, on input as on output.
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <boost/describe.hpp>

#include <string_view>

struct latin1 {
    int value{};
};
BOOST_DESCRIBE_STRUCT(latin1, (), (value))

template <>
inline constexpr std::string_view
    webcpp::data_formats::message_pack::adapters::field_name<&latin1::value> = "\xe9t\xe9";

int main() {
    latin1 out{};
    auto const status =
        webcpp::codecs::decode_into(webcpp::data_formats::message_pack::formats::message_pack,
                                    webcpp::data_formats::message_pack::byte_view(), out);
    return status ? 0 : 1;
}
