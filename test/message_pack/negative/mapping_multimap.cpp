// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a multimap could repeat a key on output and hide a duplicate on input.
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <map>
#include <string>

int main() {
    std::multimap<std::string, int> const tags{{"a", 1}, {"a", 2}};
    auto const bytes =
        webcpp::codecs::encode(webcpp::data_formats::message_pack::formats::message_pack, tags);
    return bytes ? 0 : 1;
}
