// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/adapters.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>

#include <boost/describe.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

namespace be = webcpp::data_formats::bencode;
namespace wire = webcpp::wire;

namespace {
struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))
}  // namespace

// One key for every WebCPP format. A Bencode-only name would win over it.
template <>
inline constexpr std::string_view wire::field_name<&file_entry::size> = "length";

int main() {
    constexpr std::string_view input = "d6:lengthi42e4:name5:a.bine";
    boost::system::error_code ec;

    // The shared typed reader fills the record from the native cursor.
    be::cursor native(be::as_bytes(input));
    be::adapters::wire_cursor events(native, ec);
    file_entry entry;
    wire::typed_reader<file_entry, be::adapters::wire_binding> reader(entry);
    wire::drive(events, reader, ec);
    if (ec || !reader.done()) {
        return 1;
    }
    std::cout << "Read " << entry.name << " with " << entry.size << " bytes\n";

    // Copy the document event by event into caller storage.
    be::cursor again(be::as_bytes(input));
    be::adapters::wire_cursor source(again, ec);
    std::array<std::byte, 64> storage{};
    be::span_sink sink(storage);
    be::encoder out(sink);
    be::adapters::event_writer writer(out);
    wire::encoder_visitor<decltype(writer)> copy{writer};
    wire::drive(source, copy, ec);
    if (ec || !out.done()) {
        return 2;
    }
    std::cout << "Copied " << be::as_text(be::byte_view(storage).first(sink.bytes_written()))
              << '\n';

    // Bencode has no booleans: the event is refused before the encoder sees it.
    wire::event flag{};
    flag.kind = wire::event_kind::boolean;
    wire::forward(flag, writer, ec);
    std::cout << "Boolean: " << ec.message() << '\n';
}

// end::program[]
