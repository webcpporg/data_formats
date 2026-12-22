// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/message_pack/basic_parser.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <print>
#include <span>
#include <string_view>
#include <utility>

namespace mp = webcpp::data_formats::message_pack;
using code = boost::system::error_code;

namespace {

// Named callbacks; a str arrives in fragments when the input is cut inside it.
struct printer {
    std::FILE* out = stdout;

    // Print one line; true lets the parser go on.
    template <class... Args>
    bool line(std::format_string<Args...> format, Args&&... args) {
        std::println(out, format, std::forward<Args>(args)...);
        return true;
    }

    bool on_document_begin(code& /*unused*/) { return line("begin"); }

    bool on_document_end(code& /*unused*/) { return line("end"); }

    bool on_nil(code& /*unused*/) { return line("nil"); }

    bool on_bool(bool b, code& /*unused*/) { return line("bool {}", static_cast<int>(b)); }

    bool on_int64(std::int64_t v, code& /*unused*/) { return line("int {}", v); }

    bool on_uint64(std::uint64_t v, code& /*unused*/) { return line("uint {}", v); }

    bool on_float32(float v, code& /*unused*/) { return line("float32 {:g}", v); }

    bool on_float64(double v, code& /*unused*/) { return line("float64 {:g}", v); }

    bool on_str_size(std::uint32_t n, code& /*unused*/) { return line("str of {} bytes", n); }

    bool on_str_part(std::string_view s, std::size_t n, code& /*unused*/) {
        return line("  part \"{}\" ({} so far)", s, n);
    }

    bool on_str(std::string_view s, std::size_t n, code& /*unused*/) {
        return line("  last \"{}\" ({} in all)", s, n);
    }

    // Each view covers one fragment. The final callback receives the total payload size in n.
    static bool on_bin_part(mp::byte_view /*unused*/, std::size_t /*unused*/, code& /*unused*/) {
        return true;
    }

    bool on_bin(mp::byte_view /*unused*/, std::size_t n, code& /*unused*/) {
        return line("bin {} bytes", n);
    }

    static bool on_ext_part(std::int8_t /*unused*/, mp::byte_view /*unused*/,
                            std::size_t /*unused*/, code& /*unused*/) {
        return true;
    }

    bool on_ext(std::int8_t t, mp::byte_view /*unused*/, std::size_t n, code& /*unused*/) {
        return line("ext {} with {} bytes", t, n);
    }

    bool on_array_begin(std::uint32_t n, code& /*unused*/) { return line("array of {}", n); }

    bool on_array_end(std::uint32_t /*unused*/, code& /*unused*/) { return line("array end"); }

    bool on_map_begin(std::uint32_t n, code& /*unused*/) { return line("map of {}", n); }

    bool on_map_end(std::uint32_t /*unused*/, code& /*unused*/) { return line("map end"); }
};

}  // namespace

int main() {
    // Five items followed by a second root, nil. Four-byte reads split all three payloads.
    constexpr std::array<unsigned char, 35> input = {
        0x95, 0xad, 's',  't',  'r',  'e',  'a',  'm',  'e',
        'd',  ' ',  't',  'e',  'x',  't',  0xff, 0xc3,        // -1, true
        0xc4, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,        // bin, 6 bytes
        0xc7, 0x06, 0x07, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,  // ext, type 7, 6 bytes
        0xc0,
    };
    auto const bytes = mp::byte_view(std::as_bytes(std::span(input)));

    // tag::split[]
    // Feed the bytes four at a time, as they would arrive from a network.
    mp::basic_parser<printer> parser(mp::parse_options{});
    code ec;
    std::size_t at = 0;
    while (!parser.done() && !ec) {
        auto const chunk = bytes.subspan(at, at + 4 <= bytes.size() ? 4 : bytes.size() - at);
        at += parser.write_some(true, chunk, ec);
    }
    // end::split[]
    std::println("root used {} of {} bytes", at, bytes.size());

    // tag::suffix[]
    // The suffix is the next root: reset and write it as the final fragment.
    parser.reset();
    at += parser.write_some(false, bytes.subspan(at), ec);
    // end::suffix[]
    return ec || at != bytes.size() ? 1 : 0;
}

// end::program[]
