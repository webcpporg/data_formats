// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Forward the generic events of a cursor into an encoder: a canonical input
// is reproduced byte for byte, a non-canonical one keeps its values in the
// canonical encoding, and an event UBJSON cannot represent is refused.

// tag::program[]
#include <webcpp/data_formats/ubjson.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>

#include <print>
#include <string>
#include <string_view>

namespace ub = webcpp::data_formats::ubjson;
namespace wire = webcpp::wire;
using code = boost::system::error_code;
using namespace std::string_view_literals;

namespace {

void print_hex(char const* label, std::string_view bytes) {
    std::print("{}:", label);
    for (unsigned char const c : bytes) {
        std::print(" {:02x}", c);
    }
    std::print("\n");
}

// tag::forward[]
std::string transcode(std::string_view input, code& ec) {
    std::string out;
    ub::encoder<ub::append_sink<std::string>> encoder{ub::append_sink<std::string>(out)};
    ub::adapters::event_writer<decltype(encoder)> writer{encoder};
    wire::encoder_visitor<decltype(writer)> visitor{writer};
    ub::cursor cursor(ub::as_bytes(input), ec);
    if (!ec) {
        wire::drive(cursor, visitor, ec);
    }
    return out;
}

// end::forward[]

}  // namespace

int main() {
    code ec;
    // A counted object with the smallest markers is canonical.
    constexpr auto in =
        "{#U\x01U\x01"
        "a[U\x02U\x07i\xff]"sv;
    print_hex("canonical in ", in);
    print_hex("canonical out", transcode(in, ec));
    std::println("{}", ec ? ec.message().c_str() : "ok");

    // Drop the no-op and shorten the integer while preserving the optimized array.
    constexpr auto other = "N[L\x00\x00\x00\x00\x00\x00\x00\x05[$U#U\x02\x01\x02]"sv;
    print_hex("loose in     ", other);
    print_hex("loose out    ", transcode(other, ec));
    std::println("{}", ec ? ec.message().c_str() : "ok");

    // A tag (from CBOR, say) has no UBJSON representation.
    std::string out;
    ub::encoder<ub::append_sink<std::string>> encoder{ub::append_sink<std::string>(out)};
    ub::adapters::event_writer<decltype(encoder)> writer{encoder};
    wire::event tag{};
    tag.kind = wire::event_kind::tag;
    tag.argument = 1;
    wire::forward(tag, writer, ec);
    std::println("tag: {}, {} bytes written", ec.message(), out.size());
}

// end::program[]
