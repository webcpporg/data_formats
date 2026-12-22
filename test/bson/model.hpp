// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The application schema shared by the Wire format tests: a file entry whose
// `size` is renamed `length` for every format through wire::field_name, and
// a manifest nesting a vector of entries and an unordered map of tags.

#ifndef WEBCPP_DATA_FORMATS_BSON_TEST_MODEL_HPP
#define WEBCPP_DATA_FORMATS_BSON_TEST_MODEL_HPP

#include <webcpp/data_formats/bson/types.hpp>

#include <webcpp/wire/names.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace model {

/** One file: a UTF-8 name and a size, written "length". */
struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

/** Files and free-form tags. */
struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace model

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

#endif  // WEBCPP_DATA_FORMATS_BSON_TEST_MODEL_HPP
