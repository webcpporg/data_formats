// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/views.hpp>

#include <array>
#include <cstdint>
#include <iostream>

int main() {
    namespace be = webcpp::data_formats::bencode;
    auto const wire = be::as_bytes("d6:lengthi42e4:name5:a.bine");
    std::array<be::views::index_record, 5> index{};
    std::array<be::parser_frame, 1> frames{};
    auto doc =
        be::views::parse_view(wire, index, be::parse_options(), be::parser_workspace{frames});
    if (!doc) {
        return 1;
    }

    auto length = doc->root().at("length");
    auto name = doc->root().at("name");
    if (!length || length->kind() != be::kind::integer || !name) {
        return 1;
    }
    auto size = length->try_to_number<std::uint64_t>();
    auto bytes = name->try_as_byte_string();
    if (!size || !bytes) {
        return 1;
    }
    std::cout << be::as_text(*bytes) << " has " << *size << " bytes\n";

    auto large = be::views::parse_view(be::as_bytes("i18446744073709551616e"));
    if (!large || !large->root().is_integer()) {
        return 1;
    }
    auto const n = large->root().try_to_number<std::uint64_t>();
    if (n || n.error() != be::errc::integer_overflow) {
        return 1;
    }
    std::cout << "Exact integer " << large->root().get_integer() << '\n';

    auto const truncated = be::views::parse_view(be::as_bytes("5:abc"));
    if (truncated || truncated.error().code != be::errc::incomplete_string) {
        return 1;
    }
    std::cout << "Incomplete string at byte " << truncated.error().offset.value << '\n';
}

// end::program[]
