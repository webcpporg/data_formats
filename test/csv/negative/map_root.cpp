// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: Columns are never keys: a dynamic map has no table shape.
#include <webcpp/data_formats/csv/codecs.hpp>

#include <map>
#include <string>

int main() {
    std::map<std::string, std::string> const tags{{"k", "v"}};
    return webcpp::codecs::encode(webcpp::data_formats::csv::format(), tags) ? 0 : 1;
}
