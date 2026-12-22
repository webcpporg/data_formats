// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The nested manifest through every path of the mapping: encode, the
// incremental typed parser, a cursor driving the typed reader, and an index
// with projection of a subtree.

// tag::program[]
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <webcpp/data_formats/ubjson.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

namespace {

struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

void print_hex(std::string_view bytes) {
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        char const* separator = " ";
        if (i % 16 == 0) {
            separator = i == 0 ? "  " : "\n  ";
        }
        std::print("{}{:02x}", separator, static_cast<unsigned char>(bytes[i]));
    }
    std::print("\n");
}

}  // namespace

namespace ub = webcpp::data_formats::ubjson;

int main() {
    boost::system::error_code ec;
    manifest const m{
        .files = {{.name = "demo", .size = 42}, {.name = "big", .size = 1ULL << 63U}},
        .tags = {{"kind", "test"}},
    };

    // Records are counted objects in declaration order; 2^63 is above the
    // int64 range, so it is written as H with its exact decimal spelling.
    auto const bytes_result =
        webcpp::codecs::encode(ub::format(), m, webcpp::codecs::tokens::return_string);
    if (!bytes_result) {
        return 1;
    }
    auto const& bytes = *bytes_result;
    std::println("encode: {} bytes", bytes.size());
    print_hex(bytes);

    // tag::parser_for[]
    // The incremental parser fills the destination directly, from input
    // split anywhere: here 5 bytes at a time.
    manifest streamed;
    ub::parser_for<manifest> parser(ub::parse_options{}, &streamed);
    for (std::size_t at = 0; at < bytes.size() && !ec && !parser.done(); at += 5) {
        auto const piece = std::string_view(bytes).substr(at, 5);
        parser.write_some(at + 5 < bytes.size(), piece.data(), piece.size(), ec);
    }
    // end::parser_for[]
    std::println("parser_for: {}, equal {:d}", ec ? ec.message().c_str() : "ok",
                 static_cast<int>(streamed == m));

    // tag::cursor[]
    // A cursor drives the same typed reader through the generic pump.
    manifest pulled;
    ub::cursor cursor(ub::as_bytes(bytes), ec);
    ub::adapters::typed_reader<manifest> reader(pulled);
    webcpp::wire::drive(cursor, reader, ec);
    // end::cursor[]
    std::println("cursor: {}, equal {:d}", ec ? ec.message().c_str() : "ok",
                 static_cast<int>(pulled == m));

    // tag::project[]
    // An index answers questions without copying; project converts a subtree.
    auto document = ub::parse_view(ub::as_bytes(bytes));
    if (!document) {
        return 1;
    }
    auto files = document->root().at("files");
    std::println("files: {} entries, {} index slots", files->as_array()->size(),
                 document->record_count());
    std::vector<file_entry> projected;
    ub::adapters::project(*files, projected, ec);
    // end::project[]
    std::println("project: {}, second length {}", ec ? ec.message().c_str() : "ok",
                 static_cast<unsigned long long>(projected.at(1).size));

    // Integers convert exactly: 2^63 does not fit an int64_t.
    std::int64_t narrow{};
    auto length = files->at(1)->at("length");
    ub::adapters::project(*length, narrow, ec);
    std::println("into int64: {}", ec.message());
}

// end::program[]
