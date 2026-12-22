// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Feed a document to the push parser four bytes at a time: string payloads
// arrive as fragments, everything else whole, and the outcome never depends
// on where the input was cut.

// tag::program[]
#include <webcpp/data_formats/ubjson.hpp>

#include <cstdint>
#include <cstdio>
#include <print>
#include <string_view>

namespace ub = webcpp::data_formats::ubjson;
using code = boost::system::error_code;
using namespace std::string_view_literals;

namespace {

// Each callback stays a member, as every handler's: the parser calls it on the
// handler object it holds.
// NOLINTBEGIN(readability-convert-member-functions-to-static)
// tag::handler[]
struct printer {
    bool on_document_begin(code& /*ec*/) { return true; }

    bool on_document_end(code& /*ec*/) { return std::puts("end of root") >= 0; }

    bool on_null(code& /*ec*/) { return std::puts("null") >= 0; }

    bool on_bool(bool b, code& /*ec*/) { return std::printf("bool %d\n", static_cast<int>(b)) > 0; }

    bool on_integer(std::int64_t v, ub::marker m, code& /*ec*/) {
        return std::printf("integer %lld (%c)\n", static_cast<long long>(v), static_cast<char>(m)) >
               0;
    }

    bool on_float32(float f, code& /*ec*/) { return std::printf("float32 %g\n", f) > 0; }

    bool on_float64(double d, code& /*ec*/) { return std::printf("float64 %g\n", d) > 0; }

    bool on_char(char c, code& /*ec*/) { return std::printf("char %c\n", c) > 0; }

    bool part(char const* what, std::string_view s, std::size_t n, bool last) {
        return std::printf("%s %s \"%.*s\" (%zu so far)\n", what, last ? "end" : "part",
                           static_cast<int>(s.size()), s.data(), n) > 0;
    }

    bool on_string_part(std::string_view s, std::size_t n, code& /*ec*/) {
        return part("string", s, n, false);
    }

    bool on_string(std::string_view s, std::size_t n, code& /*ec*/) {
        return part("string", s, n, true);
    }

    bool on_key_part(std::string_view s, std::size_t n, code& /*ec*/) {
        return part("key", s, n, false);
    }

    bool on_key(std::string_view s, std::size_t n, code& /*ec*/) { return part("key", s, n, true); }

    bool on_high_precision_part(std::string_view s, std::size_t n, code& /*ec*/) {
        return part("number", s, n, false);
    }

    bool on_high_precision(std::string_view s, std::size_t n, code& /*ec*/) {
        return part("number", s, n, true);
    }

    bool on_array_begin(ub::container_header h, code& /*ec*/) {
        return std::printf("array begin%s\n", h.count ? " (counted)" : "") > 0;
    }

    bool on_array_end(std::size_t n, code& /*ec*/) {
        return std::printf("array end, %zu\n", n) > 0;
    }

    bool on_object_begin(ub::container_header h, code& /*ec*/) {
        return std::printf("object begin%s\n", h.count ? " (counted)" : "") > 0;
    }

    bool on_object_end(std::size_t n, code& /*ec*/) {
        return std::printf("object end, %zu\n", n) > 0;
    }
};

// end::handler[]
// NOLINTEND(readability-convert-member-functions-to-static)

}  // namespace

int main() {
    // {"greeting": "hello, world", "n": [1, 2.5, 'x', H 1e400]} as unsized containers.
    constexpr auto input =
        "{U\x08greetingS\x55\x0chello, worldU\x01n[U\x01"
        "D\x40\x04\x00\x00\x00\x00\x00\x00"
        "CxH\x55\x05"
        "1e400]}"sv;
    // tag::feed[]
    ub::basic_parser<printer> parser(ub::parse_options{});
    code ec;
    std::size_t used = 0;
    while (used < input.size() && !ec && !parser.done()) {
        auto const piece = input.substr(used, 4);
        bool const more = used + piece.size() < input.size();
        used += parser.write_some(more, piece.data(), piece.size(), ec);
    }
    // end::feed[]
    std::println("consumed {} of {} bytes: {}", used, input.size(),
                 ec ? ec.message().c_str() : "ok");

    // A truncated input is an error at its end offset in the final write.
    ub::basic_parser<printer> cut(ub::parse_options{});
    cut.write_some(false, ub::as_bytes(input.substr(0, 20)), ec);
    std::println("truncated: {} at {}", ec.message(), cut.error_offset());
}

// end::program[]
