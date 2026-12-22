// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCH_MANIFEST_HPP
#define WEBCPP_DATA_FORMATS_BENCH_MANIFEST_HPP

#include <webcpp/wire/schema.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace model {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

struct blob {
    std::string name;
    std::vector<std::byte> data;
    bool operator==(blob const&) const = default;
};
BOOST_DESCRIBE_STRUCT(blob, (), (name, data))

}  // namespace model

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace model::detail {

/** The recorded seed of the generated inputs. */
inline constexpr std::uint64_t seed = 0x5eed'b50e'0000'2026ULL;

struct splitmix {
    std::uint64_t state;

    std::uint64_t next() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }
};

}  // namespace model::detail

inline model::file_entry small_value() {
    return {.name = "demo", .size = 42};
}

inline model::manifest records_value() {
    model::detail::splitmix r{model::detail::seed};
    model::manifest m;
    for (int i = 0; i < 1024; ++i) {
        m.files.push_back({.name = "file-" + std::to_string(i) + ".bin", .size = r.next() >> 20U});
    }
    for (int i = 0; i < 16; ++i) {
        m.tags["tag-" + std::to_string(i)] = "value-" + std::to_string(r.next() % 1000);
    }
    return m;
}

inline model::blob binary_value() {
    model::detail::splitmix r{model::detail::seed + 1};
    model::blob b;
    b.name = "payload";
    b.data.resize(std::size_t{256} * 1024);
    for (auto& x : b.data) {
        x = static_cast<std::byte>(r.next());
    }
    return b;
}

#endif
