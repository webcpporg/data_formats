// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/basic_parser.hpp>

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string_view>

namespace be = webcpp::data_formats::bencode;
using code = boost::system::error_code;

namespace {

// Accept a single byte string and report fragment sizes. No input pointer is retained.
struct receiver {
    static constexpr std::size_t max_array_size = 0;
    static constexpr std::size_t max_dictionary_size = 0;
    static constexpr std::size_t max_key_size = 0;
    static constexpr std::size_t max_bytes_size = 1024;
    static constexpr std::size_t max_integer_digits = 0;

    static bool on_document_begin(code& /*ec*/) { return true; }

    static bool on_document_end(code& /*ec*/) { return true; }

    static bool on_bytes_size(std::size_t size, code& /*ec*/) {
        std::cout << "Declared " << size << '\n';
        return true;
    }

    static bool on_bytes_part(be::byte_view chunk, std::size_t n, code& /*ec*/) {
        std::cout << "Part " << chunk.size() << " total " << n << '\n';
        return true;
    }

    static bool on_bytes(be::byte_view chunk, std::size_t n, code& /*ec*/) {
        std::cout << "Final " << chunk.size() << " total " << n << '\n';
        return true;
    }

    static bool on_array_begin(code& /*ec*/) { return false; }

    static bool on_array_end(std::size_t /*count*/, code& /*ec*/) { return false; }

    static bool on_dictionary_begin(code& /*ec*/) { return false; }

    static bool on_dictionary_end(std::size_t /*count*/, code& /*ec*/) { return false; }

    static bool on_key_part(be::byte_view /*chunk*/, std::size_t /*n*/, code& /*ec*/) {
        return false;
    }

    static bool on_key(be::byte_view /*chunk*/, std::size_t /*n*/, code& /*ec*/) { return false; }

    static bool on_integer_part(std::string_view /*digits*/, std::size_t /*n*/, code& /*ec*/) {
        return false;
    }

    static bool on_int64(std::int64_t /*value*/, std::string_view /*digits*/, std::size_t /*n*/,
                         code& /*ec*/) {
        return false;
    }

    static bool on_uint64(std::uint64_t /*value*/, std::string_view /*digits*/, std::size_t /*n*/,
                          code& /*ec*/) {
        return false;
    }

    static bool on_big_integer(std::string_view /*digits*/, std::size_t /*n*/, code& /*ec*/) {
        return false;
    }
};

}  // namespace

int main() {
    be::basic_parser<receiver> parser({});
    code ec;
    for (std::string_view const part : {"5:", "he", "", "l"}) {
        auto const used = parser.write_some(true, part.data(), part.size(), ec);
        if (ec || used != part.size() || parser.done()) {
            return 1;
        }
    }
    std::string_view const last = "loXYZ";
    auto const used = parser.write_some(false, last.data(), last.size(), ec);
    if (ec || !parser.done() || used != 2) {
        return 1;
    }
    std::cout << "Unread " << last.substr(used) << '\n';
}

// end::program[]
