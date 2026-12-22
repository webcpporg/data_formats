// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared application schema of the Wire mission: a file entry whose
// member size is renamed "length" for every format, and a manifest of
// entries with free-form tags.

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_MODEL_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_MODEL_HPP

#include <webcpp/wire/names.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace model {

/** One file of a manifest. */
struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

/** Entries in order and tags without order. */
struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace model

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace model {

/** {"name":"demo","length":42} in declaration order. */
inline constexpr std::string_view file_entry_hex =
    "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a";

/** {"files":[file_entry],"tags":{"k":"v"}} in declaration order. */
inline constexpr std::string_view manifest_hex =
    "82 a5 66 69 6c 65 73 91 82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a"
    " a4 74 61 67 73 81 a1 6b a1 76";

// The fixtures are built before main: a std::bad_alloc there ends the test program, which fails
// it, as a failed allocation should.
// NOLINTBEGIN(bugprone-throwing-static-initialization,cert-err58-cpp)

/** The file entry of the fixtures. */
inline file_entry const demo_entry{.name = "demo", .size = 42};

/** The manifest of the fixtures. */
inline manifest const demo_manifest{.files = {demo_entry}, .tags = {{"k", "v"}}};

// NOLINTEND(bugprone-throwing-static-initialization,cert-err58-cpp)

}  // namespace model

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_MODEL_HPP
