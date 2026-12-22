// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: two members resolve to the same key after renaming, so the record
// is ineligible and decode_into does not exist for it.
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <string_view>

struct twice {
    std::uint32_t a{};
    std::uint32_t b{};
};
BOOST_DESCRIBE_STRUCT(twice, (), (a, b))

template <>
inline constexpr std::string_view webcpp::data_formats::ubjson::adapters::field_name<&twice::b> =
    "a";

int main() {
    twice out;
    auto const status = webcpp::codecs::decode_into(webcpp::data_formats::ubjson::format(),
                                                    std::string_view{}, out);
    return status ? 0 : 1;
}
