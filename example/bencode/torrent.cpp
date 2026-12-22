// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/encoder.hpp>
#include <webcpp/data_formats/bencode/views.hpp>

#include <array>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

namespace be = webcpp::data_formats::bencode;

// main's standard signature requires char**, even though it does not modify argv.
// NOLINTNEXTLINE(misc-const-correctness)
int main(int argc, char** argv) {
    // B2 supplies example/torrent.input on stdin. An optional filename selects a binary file.
    std::ifstream file;
    if (argc == 2) {
        file.open(argv[1], std::ios::binary);
    }
    std::istream& source = argc == 2 ? file : std::cin;
    std::array<char, 4097> buffer{};
    source.read(buffer.data(), buffer.size());
    if (!source.eof() || source.bad() || source.gcount() == 0) {
        return 1;
    }
    auto const wire =
        be::as_bytes(std::string_view(buffer.data(), static_cast<std::size_t>(source.gcount())));
    auto field = be::views::find_view(wire, "info");
    if (!field) {
        return 1;
    }
    // Pass these original bytes, including both dictionary markers, to a v1 SHA-1 consumer.
    auto const input = field->encoded_bytes();
    be::parse_options options;
    options.initial_index_capacity = 9;
    auto doc = be::parse_view(input, options);
    if (!doc || !doc->root().is_object()) {
        return 1;
    }
    auto name = doc->root().at("name");
    auto pieces = doc->root().at("pieces");
    if (!name || !name->is_byte_string() || !pieces || !pieces->is_byte_string()) {
        return 1;
    }
    auto const hashes = pieces->payload_bytes();
    if (hashes.size() % 20 != 0) {
        return 1;
    }
    std::cout << "Bytes to hash " << input.size() << '\n';
    std::cout << "Piece hashes " << hashes.size() / 20 << '\n';

    // Write an updated torrent in separate storage. Offsets inside info are relative to it.
    auto const offset = field->source_range().begin.value;
    auto const where = name->source_range();
    std::array<std::byte, 4128> output{};
    be::span_sink sink(output);
    be::encoder text(sink);
    if (!sink.write(wire.first(offset + where.begin.value)) ||
        !text.bytes(be::as_bytes("renamed.txt")) || !text.finish() ||
        !sink.write(wire.subspan(offset + where.end.value))) {
        return 1;
    }
    auto updated = be::views::find_view(be::byte_view(output).first(sink.bytes_written()), "info");
    if (!updated) {
        return 1;
    }
    auto renamed = be::views::find_view(updated->encoded_bytes(), "name");
    auto copied = be::views::find_view(updated->encoded_bytes(), "pieces");
    if (!renamed || be::as_text(renamed->encoded_bytes()) != "11:renamed.txt" || !copied ||
        be::as_text(copied->encoded_bytes()) != be::as_text(pieces->encoded_bytes())) {
        return 1;
    }
    std::cout << "New info bytes " << updated->encoded_bytes().size() << '\n';
}

// end::program[]
