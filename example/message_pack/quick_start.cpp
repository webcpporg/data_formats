// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/message_pack.hpp>

#include <array>
#include <cstddef>
#include <print>
#include <vector>

namespace mp = webcpp::data_formats::message_pack;

namespace {

char const* name_of(mp::event_kind kind) {
    switch (kind) {
        case mp::event_kind::nil: return "nil";
        case mp::event_kind::boolean: return "boolean";
        case mp::event_kind::integer: return "integer";
        case mp::event_kind::floating: return "floating";
        case mp::event_kind::str: return "str";
        case mp::event_kind::bin: return "bin";
        case mp::event_kind::ext: return "ext";
        case mp::event_kind::begin_array: return "begin_array";
        case mp::event_kind::end_array: return "end_array";
        case mp::event_kind::begin_map: return "begin_map";
        case mp::event_kind::end_map: return "end_map";
    }
    return "?";
}

void print_hex(mp::byte_view bytes) {
    char const* separator = "";
    for (auto const b : bytes) {
        std::print("{}{:02x}", separator, std::to_integer<unsigned>(b));
        separator = " ";
    }
    std::println("");
}

}  // namespace

int main() {
    // tag::encode[]
    // Write {"a":42}: the encoder checks counts and picks minimal formats.
    std::vector<std::byte> out;
    mp::encoder writer(mp::append_sink<std::vector<std::byte>>(out), mp::encode_options{});
    if (!writer.begin_map(1) || !writer.str("a") || !writer.integer(42) || !writer.end_map() ||
        !writer.finish()) {
        return 1;
    }
    print_hex(out);  // 81 a1 61 2a
    // end::encode[]

    // tag::view[]
    // Index the bytes once, then navigate without reparsing.
    auto document = mp::parse_view(out);
    if (!document) {
        return 2;
    }
    auto const answer = document->root().at("a");
    if (!answer) {
        return 3;
    }
    std::println("a = {}, encoded in {} byte(s)", answer->as_integer<int>().value(),
                 answer->encoded_size());
    // end::view[]

    // tag::fixed[]
    // Or index into caller records: the index takes no allocation.
    std::array<mp::views::index_record, 8> slots{};
    auto const fixed = mp::parse_view(out, slots);
    if (!fixed) {
        return 3;
    }
    std::println("{} records in caller storage", fixed->record_count());
    // end::fixed[]

    // tag::cursor[]
    // Pull native events: every wire format, position and offset is visible.
    mp::cursor events(out);
    boost::system::error_code ec;
    for (; !events.done(); events.next(ec)) {
        auto const& e = events.current();
        std::println("offset {} depth {} {}", e.offset, static_cast<unsigned>(e.depth),
                     name_of(e.kind));
    }
    // end::cursor[]
    return ec ? 4 : 0;
}

// end::program[]
