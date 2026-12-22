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
#include <iostream>

int main() {
    namespace be = webcpp::data_formats::bencode;
    std::array<std::byte, 20> id{};
    id.back() = std::byte{0xff};
    std::array<std::byte, 96> output{};
    std::array<std::byte, 3> keys{};
    be::span_sink sink(output);
    be::encoder writer(sink, be::serialize_options(), be::encoder_workspace{keys});

    // BEP 5 ping query. Supply the keys in ascending byte order at each level.
    if (!writer.begin_object() || !writer.key("a") || !writer.begin_object() || !writer.key("id") ||
        !writer.bytes(id) || !writer.end_object() || !writer.key("q") ||
        !writer.bytes(be::as_bytes("ping")) || !writer.key("t") ||
        !writer.bytes(be::as_bytes("aa")) || !writer.key("y") || !writer.bytes(be::as_bytes("q")) ||
        !writer.end_object() || !writer.finish()) {
        return 1;
    }
    auto const message = be::byte_view(output).first(sink.bytes_written());
    auto doc = be::views::parse_view(message);
    if (!doc) {
        return 1;
    }
    auto args = doc->root().at("a");
    if (!args) {
        return 1;
    }
    auto node = args->at("id");
    if (!node || !node->is_byte_string() || be::as_text(node->payload_bytes()) != be::as_text(id)) {
        return 1;
    }
    std::cout << "Ping bytes " << message.size() << '\n';
    std::cout << "Node ID bytes " << node->payload_bytes().size() << '\n';
}

// end::program[]
