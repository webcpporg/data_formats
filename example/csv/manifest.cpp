// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv/codecs.hpp>

#include <webcpp/data_formats/csv.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

// The shared manifest nests a sequence and a map. A CSV table holds rows of
// fields, so `codecs::encode(csv::format(), manifest)` does not compile: the shape is
// refused at compile time instead of being flattened in some guessed way.
struct manifest {
    std::vector<file_entry> files;
    std::map<std::string, std::string> tags;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

// The application decides the tables: the files, and the tags as key and value columns.
struct tag {
    std::string key;
    std::string value;
};
BOOST_DESCRIBE_STRUCT(tag, (), (key, value))

void print(std::string_view text) {
    for (char const c : text) {
        std::cout << (c == '\r' ? std::string_view("\\r") : std::string_view(&c, 1));
    }
}

}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

int main() {
    namespace csv = webcpp::data_formats::csv;
    static_assert(!csv::table_source<manifest>);
    static_assert(csv::table_source<std::vector<file_entry>>);

    manifest const m{
        .files = {{.name = "a.txt", .size = 1}, {.name = "b, c.txt", .size = 22}},
        .tags = {{"owner", "ops"}, {"tier", "gold"}},
    };
    std::vector<tag> tags;
    tags.reserve(m.tags.size());
    for (auto const& [k, v] : m.tags) {
        tags.push_back({.key = k, .value = v});
    }
    boost::system::error_code ec;
    auto const files_text_result = webcpp::codecs::encode(csv::format(), m.files);
    if (!files_text_result) {
        return 1;
    }
    auto const& files_text = *files_text_result;
    auto const tags_text_result = webcpp::codecs::encode(csv::format(), tags);
    if (!tags_text_result) {
        return 1;
    }
    auto const& tags_text = *tags_text_result;
    if (ec) {
        return 1;
    }
    print(files_text);
    print(tags_text);

    // Read both tables back: one through the parser, one through an index.
    manifest back;
    ec = webcpp::codecs::decode_into(csv::format(), files_text, back.files).error();
    auto doc = csv::parse_view(tags_text, csv::parse_options{.dialect = csv::table_dialect});
    std::vector<tag> read_tags;
    if (ec || !doc) {
        return 1;
    }
    csv::adapters::project(*doc, read_tags, ec);
    for (auto& t : read_tags) {
        back.tags.emplace(std::move(t.key), std::move(t.value));
    }
    if (ec) {
        return 1;
    }
    std::cout << back.files.size() << " files, " << back.tags.size() << " tags, owner "
              << back.tags["owner"] << '\n';
}

// end::program[]
