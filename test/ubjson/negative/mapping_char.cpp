// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a char member has no UBJSON mapping (it is neither an integer nor
// text), so a record holding one is not a source.
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <boost/describe.hpp>

struct letter {
    char c{};
};
BOOST_DESCRIBE_STRUCT(letter, (), (c))

int main() {
    auto const status = webcpp::codecs::encode(webcpp::data_formats::ubjson::format(), letter{},
                                               webcpp::codecs::tokens::return_string);
    return status ? 0 : 1;
}
