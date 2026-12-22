// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <span>
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace

// Every format writes `size` as "length".
template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

int main() {
    manifest const m{
        .files = {{.name = "a.bin", .size = 1024}, {.name = "b.bin", .size = 7}},
        .tags = {{"team", "qa"}, {"env", "dev"}},
    };

    // Sort map keys so the bytes do not depend on the hash table.
    boost::system::error_code ec;
    auto const bytes_result =
        webcpp::codecs::encode(bson::format{.maps = bson::map_order::bytewise}, m);
    if (!bytes_result) {
        return 1;
    }
    auto const& bytes = std::as_bytes(std::span(*bytes_result));
    std::println("serialized: {} bytes, {}", bytes.size(), ec ? ec.message() : "ok");

    // Read it straight into a fresh value: no index, no intermediate document.
    manifest direct;
    ec = webcpp::codecs::decode_into(bson::format(), bytes, direct).error();
    std::println("decode_into: {}, equal {:d}", ec ? ec.message() : "ok", direct == m);

    // Or navigate a view first and project only one part of it.
    auto doc = bson::parse_view(bytes);
    if (!doc) {
        return 1;
    }
    auto files = doc->root().at("files");
    std::vector<file_entry> listed;
    bson::adapters::project(*files, listed, ec);
    for (auto const& f : listed) {
        std::println("  {}: {} bytes", f.name, f.size);
    }
    for (auto [key, value] : *doc->root().at("tags")->as_document()) {
        std::println("  tag {}={}", key, *value.as_string());
    }

    // Records are closed: an unknown field is reported, unless ignored on purpose.
    file_entry entry;
    bson::adapters::project(*doc->root().at("files")->at(std::size_t{0}), entry, ec);
    std::println("first entry: {} {}", ec ? ec.message() : "ok", entry.name);
    std::unordered_map<std::string, std::uint64_t> wrong;
    ec = webcpp::codecs::decode_into(bson::format(), bytes, wrong).error();
    std::println("as a map of integers: {}", ec.message());
    std::vector<file_entry> unused;
    bson::adapters::project(doc->root(), unused, ec);
    std::println("the root as a sequence: {}", ec.message());
    file_entry strict;
    bson::adapters::project(doc->root(), strict, ec);
    std::println("the root as a file entry: {}", ec.message());
    bson::adapters::project(doc->root(), strict, ec, {.unknown = wire::unknown_keys::ignore});
    std::println("ignoring unknown keys: {}", ec.message());
}

// end::program[]
