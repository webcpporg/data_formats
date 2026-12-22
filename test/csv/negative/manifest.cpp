// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A record holding a sequence and a map has no table shape (unsupported_shape).
#include <webcpp/data_formats/csv/codecs.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

int main() {
    manifest const m;
    return webcpp::codecs::encode(webcpp::data_formats::csv::format(), m) ? 0 : 1;
}
