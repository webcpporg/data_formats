// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Small fixtures shared by the streaming, cursor, view, differential and
// fuzz smoke tests: valid documents covering every type, and malformed ones
// with their expected error and offset.

#ifndef WEBCPP_DATA_FORMATS_BSON_TEST_FIXTURES_HPP
#define WEBCPP_DATA_FORMATS_BSON_TEST_FIXTURES_HPP

#include "build.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson/error.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

namespace webcpp::test {

/** Valid documents, each small enough for exhaustive splitting. */
inline std::vector<bytes> valid_fixtures() {
    bytes const id = hex("0102030405060708090a0b0c");
    return {
        hex("0c 00 00 00 10 61 00 2a 00 00 00 00"),
        doc({}),
        doc({
            elem(0x01, "d", le(std::bit_cast<std::uint64_t>(-0.0), 8)),
            elem(0x02, "s", str(std::string_view("a\0\xc3\xa9\xe2\x98\x86\xf0\x9f\x98\x80\0", 12))),
            elem(0x12, "l", le(static_cast<std::uint64_t>(-1), 8)),
        }),
        doc({
            elem(0x03, "o",
                 doc({elem(0x04, "a", doc({elem(0x0a, "0", {}), elem(0x08, "1", byte1(1))}))})),
            elem(0x10, "after", i32(7)),
        }),
        doc({
            elem(0x05, "b", binary(0, hex("00ff00ff"))),
            elem(0x05, "o", hex("06000000 02 02000000 ffff")),
            elem(0x05, "e", binary(0x80, {})),
        }),
        doc({
            elem(0x06, "u", {}),
            elem(0x07, "i", id),
            elem(0x09, "t", le(1, 8)),
            elem(0x0a, "n", {}),
            elem(0x11, "T", le(0xffffffffffffffffULL, 8)),
            elem(0x13, "D", hex("0100000000000000000000000000407c")),
            elem(0xff, "m", {}),
            elem(0x7f, "M", {}),
        }),
        doc({
            elem(0x0b, "r", cat({cstr("^ab\xc3\xa9"), cstr("ix")})),
            elem(0x0c, "p", cat({str("db.c"), id})),
            elem(0x0d, "j", str("f()")),
            elem(0x0e, "y", str("sym")),
        }),
        doc({
            elem(0x0f, "w",
                 code_with_scope("x+y", doc({
                                            elem(0x10, "x", i32(1)),
                                            elem(0x0f, "inner", code_with_scope("", doc({}))),
                                        }))),
            elem(0x10, "z", i32(std::numeric_limits<std::int32_t>::min())),
        }),
        doc({elem(0x10, "dup", i32(1)), elem(0x10, "dup", i32(2)), elem(0x0a, "", {})}),
        // The shared manifest shape, so typed paths see a matching document.
        doc({
            elem(0x04, "files",
                 doc({
                     elem(0x03, "0",
                          doc({elem(0x02, "name", str("a")), elem(0x12, "length", le(1, 8))})),
                 })),
            elem(0x03, "tags", doc({elem(0x02, "k", str("v"))})),
        }),
    };
}

/** A malformed input with its expected error and offset. */
struct broken {
    bytes input;
    bson::errc code;
    std::size_t offset;
};

/** Malformed inputs whose root length covers the input exactly or overruns it. */
inline std::vector<broken> broken_fixtures() {
    using bson::errc;
    auto const scope = doc({elem(0x10, "m", i32(2)), elem(0x10, "n", i32(3))});
    return {
        {.input = hex("ffffffff 10 6100 2a000000 00"), .code = errc::negative_length, .offset = 0},
        {
            .input = hex("04000000 10 6100 2a000000 00"),
            .code = errc::document_too_short,
            .offset = 0,
        },
        {.input = hex("0d000000 10 6100 2a000000 00"), .code = errc::document_overrun, .offset = 0},
        {
            .input = hex("0d000000 10 6100 2a000000 00 00"),
            .code = errc::unexpected_terminator,
            .offset = 11,
        },
        {.input = hex("0b000000 10 6100 2a000000"), .code = errc::element_overrun, .offset = 7},
        {
            .input = hex("0c000000 10 6100 2a000000 01"),
            .code = errc::invalid_terminator,
            .offset = 11,
        },
        {
            .input = hex("0c000000 14 6100 2a000000 00"),
            .code = errc::unknown_element_type,
            .offset = 4,
        },
        {
            .input = hex("0c000000 10 616161616161 00"),
            .code = errc::unterminated_cstring,
            .offset = 5,
        },
        {
            .input = hex("14000000 03 6100 0d000000 10 6100 2a000000 00 00"),
            .code = errc::document_overrun,
            .offset = 7,
        },
        {
            .input = doc({elem(0x02, "q", cat({i32(4), raw("xyz\x01")}))}),
            .code = errc::unterminated_string,
            .offset = 14,
        },
        {.input = doc({elem(0x02, "q", str("\xe9"))}), .code = errc::invalid_utf8, .offset = 11},
        {
            .input = doc({elem(0x05, "z", cat({i32(6), byte1(2), i32(3), hex("1234")}))}),
            .code = errc::invalid_old_binary_length,
            .offset = 12,
        },
        {.input = doc({elem(0x08, "t", byte1(3))}), .code = errc::invalid_boolean, .offset = 7},
        {
            .input = cat({i32(40), byte1(0x0f), cstr("w"), i32(0), str("efgh"), scope, byte1(0)}),
            .code = errc::invalid_code_with_scope_length,
            .offset = 7,
        },
        {
            .input = cat({i32(40), byte1(0x0f), cstr("w"), i32(31), str("efgh"), scope, byte1(0)}),
            .code = errc::document_overrun,
            .offset = 20,
        },
        {
            .input =
                cat({i32(16), byte1(0x0b), cstr("r"), cstr("xyz"), cstr("s"), cstr("x"), byte1(0)}),
            .code = errc::unknown_element_type,
            .offset = 13,
        },
        {
            .input = doc({elem(0x0c, "p", cat({str("\xe9"), hex("0102030405060708090a0b0c")}))}),
            .code = errc::invalid_utf8,
            .offset = 11,
        },
        {
            .input = doc({elem(0x04, "v", cat({i32(11), elem(0x10, "0", i32(7)), byte1(0)}))}),
            .code = errc::element_overrun,
            .offset = 14,
        },
        {
            .input = hex("0d000000 04 6100 05000000 01 00"),
            .code = errc::invalid_terminator,
            .offset = 11,
        },
        {.input = hex("08000000 0a ff00 00"), .code = errc::invalid_utf8, .offset = 5},
    };
}

}  // namespace webcpp::test

#endif  // WEBCPP_DATA_FORMATS_BSON_TEST_FIXTURES_HPP
