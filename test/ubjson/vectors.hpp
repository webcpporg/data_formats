// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The test vectors of the UBJSON specification checklist (spec-ubjson
// section 15): valid inputs with their canonical trace and invalid inputs
// with their error and absolute byte offset. Derived from the Draft 12 text;
// no external corpus is copied.

#ifndef WEBCPP_DATA_FORMATS_UBJSON_TEST_VECTORS_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_TEST_VECTORS_HPP

#include "support.hpp"

#include <string>
#include <vector>

namespace test {

using ub::errc;

struct valid_case {
    char const* id;
    std::string input;
    std::string trace;
};

struct invalid_case {
    char const* id;
    std::string input;
    errc error;
    std::size_t offset;
};

inline std::string repeat(std::string const& token, std::size_t n) {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) {
        out += ((i != 0u) ? " " : "") + token;
    }
    return out;
}

inline std::vector<valid_case> valid_cases() {
    std::string const privet = "\xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82";
    return {
        // Scalars.
        {.id = "V01", .input = "5a", .trace = "Z"},
        {.id = "V02", .input = "54", .trace = "T"},
        {.id = "V03", .input = "46", .trace = "F"},
        {.id = "V04", .input = "69 80", .trace = "i-128"},
        {.id = "V05", .input = "69 7f", .trace = "i127"},
        {.id = "V06", .input = "69 ff", .trace = "i-1"},
        {.id = "V07", .input = "55 00", .trace = "U0"},
        {.id = "V08", .input = "55 ff", .trace = "U255"},
        {.id = "V09", .input = "49 80 00", .trace = "I-32768"},
        {.id = "V10", .input = "49 01 00", .trace = "I256"},
        {.id = "V11", .input = "49 fe ff", .trace = "I-257"},
        {.id = "V12", .input = "6c 7f ff ff ff", .trace = "l2147483647"},
        {.id = "V13", .input = "6c 80 00 00 00", .trace = "l-2147483648"},
        {.id = "V14", .input = "4c 7f ff ff ff ff ff ff ff", .trace = "L9223372036854775807"},
        {.id = "V15", .input = "4c 80 00 00 00 00 00 00 00", .trace = "L-9223372036854775808"},
        {.id = "V16", .input = "4c 00 00 00 00 00 00 00 05", .trace = "L5"},
        {.id = "V17", .input = "64 3f 80 00 00", .trace = "d3f800000"},
        {.id = "V18", .input = "64 40 48 f5 c3", .trace = "d4048f5c3"},
        {.id = "V19", .input = "44 40 fb a5 bc 94 bc 34 cf", .trace = "D40fba5bc94bc34cf"},
        {.id = "V20", .input = "44 80 00 00 00 00 00 00 00", .trace = "D8000000000000000"},
        {.id = "V21", .input = "64 7f 80 00 00", .trace = "d7f800000"},
        {.id = "V21b", .input = "44 7f f8 00 00 00 00 00 01", .trace = "D7ff8000000000001"},
        {
            .id = "V22",
            .input = "48 69 16 33 2e 31 34 31 35 39 32 36 35 33 35 38 39 37 39 33 32 33 38 34 36",
            .trace = "H\"3.14159265358979323846\"",
        },
        {
            .id = "V23",
            .input = "48 55 13 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 30 38",
            .trace = "H\"9223372036854775808\"",
        },
        {
            .id = "V24",
            .input = "48 55 0a 2d 31 2e 39 33 45 2b 31 39 30",
            .trace = "H\"-1.93E+190\"",
        },
        {.id = "V25", .input = "48 55 02 2d 30", .trace = "H\"-0\""},
        {.id = "V25b", .input = "48 55 01 30", .trace = "H\"0\""},
        {.id = "V25c", .input = "48 55 06 31 2e 35 65 2d 33", .trace = "H\"1.5e-3\""},
        {.id = "V26", .input = "43 61", .trace = "C97"},
        {.id = "V27", .input = "43 00", .trace = "C0"},
        {.id = "V28", .input = "43 7f", .trace = "C127"},
        {.id = "V29", .input = "53 55 00", .trace = "S\"\""},
        {.id = "V30", .input = "53 69 00", .trace = "S\"\""},
        {.id = "V31", .input = "53 69 05 68 65 6c 6c 6f", .trace = "S\"hello\""},
        {
            .id = "V32",
            .input = "53 69 0c d0 bf d1 80 d0 b8 d0 b2 d0 b5 d1 82",
            .trace = "S" + quote(privet),
        },
        {.id = "V33", .input = "53 4c 00 00 00 00 00 00 00 01 41", .trace = "S\"A\""},
        {.id = "V34", .input = "53 55 01 00", .trace = R"(S"\x00")"},
        {.id = "V35", .input = "53 49 00 02 68 69", .trace = "S\"hi\""},
        {.id = "V36", .input = "53 6c 00 00 00 02 68 69", .trace = "S\"hi\""},
        {.id = "V37", .input = "53 55 04 f0 9f 98 80", .trace = R"(S"\xf0\x9f\x98\x80")"},
        // Containers.
        {.id = "V40", .input = "5b 5d", .trace = "[ ]"},
        {.id = "V41", .input = "7b 7d", .trace = "{ }"},
        {.id = "V42", .input = "5b 23 55 00", .trace = "[#0 ]"},
        {.id = "V43", .input = "7b 23 55 00", .trace = "{#0 }"},
        {.id = "V44", .input = "5b 24 55 23 55 00", .trace = "[$U#0 ]"},
        {.id = "V45", .input = "5b 55 01 55 02 5d", .trace = "[ U1 U2 ]"},
        {.id = "V46", .input = "5b 23 55 02 55 01 55 02", .trace = "[#2 U1 U2 ]"},
        {.id = "V47", .input = "5b 24 55 23 55 02 01 02", .trace = "[$U#2 U1 U2 ]"},
        {.id = "V48", .input = "5b 24 69 23 69 02 01 02", .trace = "[$i#2 i1 i2 ]"},
        {.id = "V49", .input = "5b 24 49 23 69 02 01 00 ff 00", .trace = "[$I#2 I256 I-256 ]"},
        {
            .id = "V50",
            .input = "5b 24 64 23 55 02 3f 80 00 00 40 00 00 00",
            .trace = "[$d#2 d3f800000 d40000000 ]",
        },
        {.id = "V51", .input = "5b 24 46 23 55 03", .trace = "[$F#3 F F F ]"},
        {.id = "V52", .input = "5b 24 54 23 55 02", .trace = "[$T#2 T T ]"},
        {.id = "V53", .input = "5b 24 5a 23 55 02", .trace = "[$Z#2 Z Z ]"},
        {
            .id = "V54",
            .input = "5b 24 46 23 49 02 00",
            .trace = "[$F#512 " + repeat("F", 512) + " ]",
        },
        {
            .id = "V55",
            .input = "7b 24 5a 23 55 02 55 01 61 55 01 62",
            .trace = R"({$Z#2 K"a" Z K"b" Z })",
        },
        {
            .id = "V56",
            .input = "7b 24 55 23 55 02 55 01 61 01 55 01 62 02",
            .trace = R"({$U#2 K"a" U1 K"b" U2 })",
        },
        {
            .id = "V57",
            .input = "7b 24 49 23 69 02 69 05 66 69 72 73 74 01 00 69 06 73 65 63 6f 6e 64 ff 00",
            .trace = R"({$I#2 K"first" I256 K"second" I-256 })",
        },
        {.id = "V58", .input = "5b 24 53 23 55 02 55 01 61 55 00", .trace = R"([$S#2 S"a" S"" ])"},
        {.id = "V59", .input = "5b 24 43 23 55 02 61 62", .trace = "[$C#2 C97 C98 ]"},
        {.id = "V60", .input = "5b 24 48 23 55 01 55 01 30", .trace = "[$H#1 H\"0\" ]"},
        {
            .id = "V61",
            .input = "5b 24 5b 23 55 02 23 55 01 55 05 5d",
            .trace = "[$[#2 [#1 U5 ] [ ] ]",
        },
        {
            .id = "V62",
            .input = "5b 24 5b 23 55 01 24 55 23 55 02 01 02",
            .trace = "[$[#1 [$U#2 U1 U2 ] ]",
        },
        {.id = "V63", .input = "5b 24 7b 23 55 01 55 01 61 54 7d", .trace = "[${#1 { K\"a\" T } ]"},
        {.id = "V64", .input = "7b 55 01 61 55 01 7d", .trace = "{ K\"a\" U1 }"},
        {.id = "V65", .input = "7b 69 01 61 69 01 7d", .trace = "{ K\"a\" i1 }"},
        {.id = "V66", .input = "7b 23 55 01 55 01 61 54", .trace = "{#1 K\"a\" T }"},
        {.id = "V67", .input = "7b 55 00 5a 7d", .trace = "{ K\"\" Z }"},
        {
            .id = "V68",
            .input = "7b 23 55 01 55 02 6f 63 5b 23 55 04 55 00 55 01 55 02 55 03",
            .trace = "{#1 K\"oc\" [#4 U0 U1 U2 U3 ] }",
        },
        {.id = "V69", .input = "7b 55 02 6f 63 5b 55 00 5d 7d", .trace = "{ K\"oc\" [ U0 ] }"},
        {.id = "V70", .input = "5b 5b 24 5a 23 55 01 5a 5d", .trace = "[ [$Z#1 Z ] Z ]"},
        // Every remaining optimized type and every integer marker as a length or count.
        {.id = "V71", .input = "5b 24 6c 23 55 01 00 00 00 05", .trace = "[$l#1 l5 ]"},
        {.id = "V72", .input = "5b 24 4c 23 55 01 00 00 00 00 00 00 00 05", .trace = "[$L#1 L5 ]"},
        {
            .id = "V73",
            .input = "5b 24 44 23 55 01 3f f0 00 00 00 00 00 00",
            .trace = "[$D#1 D3ff0000000000000 ]",
        },
        {
            .id = "V74",
            .input = "7b 24 53 23 55 01 55 01 61 55 01 62",
            .trace = R"({$S#1 K"a" S"b" })",
        },
        {.id = "V75", .input = "7b 24 5b 23 55 01 55 01 61 5d", .trace = "{$[#1 K\"a\" [ ] }"},
        {.id = "V76", .input = "7b 24 54 23 55 01 55 01 61", .trace = "{$T#1 K\"a\" T }"},
        {
            .id = "V77",
            .input = "7b 24 48 23 55 01 55 01 61 55 02 2d 31",
            .trace = R"({$H#1 K"a" H"-1" })",
        },
        {
            .id = "V78",
            .input = "7b 24 7b 23 55 01 55 01 61 23 55 00",
            .trace = "{${#1 K\"a\" {#0 } }",
        },
        {.id = "V79", .input = "7b 49 00 01 61 5a 7d", .trace = "{ K\"a\" Z }"},
        {.id = "V80", .input = "7b 6c 00 00 00 01 61 5a 7d", .trace = "{ K\"a\" Z }"},
        {.id = "V81", .input = "7b 4c 00 00 00 00 00 00 00 01 61 5a 7d", .trace = "{ K\"a\" Z }"},
        {.id = "V82", .input = "5b 23 69 01 5a", .trace = "[#1 Z ]"},
        {.id = "V83", .input = "5b 23 49 00 01 5a", .trace = "[#1 Z ]"},
        {.id = "V84", .input = "5b 23 6c 00 00 00 01 5a", .trace = "[#1 Z ]"},
        {.id = "V85", .input = "5b 23 4c 00 00 00 00 00 00 00 01 5a", .trace = "[#1 Z ]"},
        {.id = "V86", .input = "5b 24 5b 23 55 01 5d", .trace = "[$[#1 [ ] ]"},
        {.id = "V87", .input = "5b 24 43 23 55 01 4e", .trace = "[$C#1 C78 ]"},
        {.id = "V88", .input = "7b 24 5a 23 55 00", .trace = "{$Z#0 }"},
        {
            .id = "V89",
            .input =
                "5b 5a 54 46 69 01 55 02 49 00 03 6c 00 00 00 04 4c 00 00 00 00 00 00 00 05 "
                "64 3f 80 00 00 44 3f f0 00 00 00 00 00 00 48 55 01 37 43 38 53 55 01 39 5b 5d "
                "7b 7d 5d",
            .trace =
                R"([ Z T F i1 U2 I3 l4 L5 d3f800000 D3ff0000000000000 H"7" C56 S"9" [ ] { } ])",
        },
        // No-op placement (spec-ubjson section 7), and no-op bytes inside payloads.
        {.id = "N01", .input = "5b 4e 55 01 4e 4e 55 02 4e 5d", .trace = "[ U1 U2 ]"},
        {.id = "N02", .input = "7b 4e 55 01 61 54 4e 7d", .trace = "{ K\"a\" T }"},
        {.id = "N03", .input = "7b 55 01 61 4e 54 7d", .trace = "{ K\"a\" T }"},
        {.id = "N04", .input = "4e 4e 5a", .trace = "Z"},
        {.id = "N05", .input = "5a 4e", .trace = "Z"},
        {.id = "N06", .input = "5b 23 55 02 4e 55 01 55 02", .trace = "[#2 U1 U2 ]"},
        {.id = "N13", .input = "7b 23 55 01 4e 55 01 61 4e 54", .trace = "{#1 K\"a\" T }"},
        {.id = "N14", .input = "5b 24 55 23 55 02 4e 4e", .trace = "[$U#2 U78 U78 ]"},
        {.id = "N15", .input = "53 55 01 4e", .trace = "S\"N\""},
        {.id = "N16", .input = "55 4e", .trace = "U78"},
        {.id = "N17", .input = "7b 55 01 4e 5a 7d", .trace = "{ K\"N\" Z }"},
    };
}

inline std::vector<invalid_case> invalid_cases() {
    std::string deep(std::size_t{65} * 3, ' ');
    for (std::size_t i = 0; i < 65; ++i) {
        deep.replace(i * 3, 2, "5b");
    }
    return {
        {.id = "E01", .input = "", .error = errc::incomplete, .offset = 0},
        {.id = "E02a", .input = "41", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02b", .input = "42", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02u", .input = "75", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02m", .input = "6d", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02M", .input = "4d", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02h", .input = "68", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02E", .input = "45", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02s", .input = "73", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02A", .input = "61", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02o", .input = "6f", .error = errc::invalid_marker, .offset = 0},
        {.id = "E02O", .input = "4f", .error = errc::invalid_marker, .offset = 0},
        {.id = "E03a", .input = "5d", .error = errc::unexpected_close, .offset = 0},
        {.id = "E03b", .input = "7d", .error = errc::unexpected_close, .offset = 0},
        {.id = "E03c", .input = "24", .error = errc::invalid_marker, .offset = 0},
        {.id = "E03d", .input = "23", .error = errc::invalid_marker, .offset = 0},
        {.id = "E04", .input = "49 01", .error = errc::incomplete, .offset = 2},
        {.id = "E05", .input = "4c 00 00", .error = errc::incomplete, .offset = 3},
        {.id = "E06", .input = "64 3f 80", .error = errc::incomplete, .offset = 3},
        {.id = "E07", .input = "53 55 05 68 65", .error = errc::incomplete, .offset = 5},
        {.id = "E08", .input = "5b 55 01", .error = errc::incomplete, .offset = 3},
        {.id = "E09", .input = "7b 55 01 61", .error = errc::incomplete, .offset = 4},
        {.id = "E10", .input = "5b 23 55 03 55 01 55 02", .error = errc::incomplete, .offset = 8},
        {.id = "E11", .input = "53 69 ff", .error = errc::negative_length, .offset = 1},
        {.id = "E12", .input = "53 49 ff ff", .error = errc::negative_length, .offset = 1},
        {
            .id = "E13",
            .input = "53 4c ff ff ff ff ff ff ff ff",
            .error = errc::negative_length,
            .offset = 1,
        },
        {.id = "E14", .input = "5b 23 69 ff", .error = errc::negative_length, .offset = 2},
        {.id = "E14b", .input = "7b 69 ff", .error = errc::negative_length, .offset = 1},
        {.id = "E15", .input = "53 64 3f 80 00 00", .error = errc::invalid_length, .offset = 1},
        {.id = "E16", .input = "53 43 01 41", .error = errc::invalid_length, .offset = 1},
        {.id = "E17", .input = "53 48 55 01 31 41", .error = errc::invalid_length, .offset = 1},
        {.id = "E18", .input = "53 5a", .error = errc::invalid_length, .offset = 1},
        {.id = "E19", .input = "53 55 01 ff", .error = errc::invalid_utf8, .offset = 3},
        {.id = "E20", .input = "53 55 01 80", .error = errc::invalid_utf8, .offset = 3},
        {.id = "E21", .input = "53 55 02 c0 80", .error = errc::invalid_utf8, .offset = 3},
        {.id = "E22", .input = "53 55 03 ed a0 80", .error = errc::invalid_utf8, .offset = 4},
        {.id = "E23", .input = "53 55 04 f4 90 80 80", .error = errc::invalid_utf8, .offset = 4},
        {.id = "E24", .input = "53 55 01 c3", .error = errc::invalid_utf8, .offset = 3},
        {.id = "E24b", .input = "53 55 03 41 e2 82", .error = errc::invalid_utf8, .offset = 4},
        {.id = "E25", .input = "7b 55 01 ff 5a 7d", .error = errc::invalid_utf8, .offset = 3},
        {.id = "E26a", .input = "43 80", .error = errc::invalid_char, .offset = 1},
        {.id = "E26b", .input = "43 ff", .error = errc::invalid_char, .offset = 1},
        {.id = "E27", .input = "5b 24 43 23 55 01 80", .error = errc::invalid_char, .offset = 6},
        {.id = "E28", .input = "5b 24 55 55 01 5d", .error = errc::missing_count, .offset = 3},
        {.id = "E29", .input = "7b 24 55 7d", .error = errc::missing_count, .offset = 3},
        {.id = "E30", .input = "5b 23 55 01 24 55 01", .error = errc::invalid_marker, .offset = 4},
        {
            .id = "E31a",
            .input = "5b 24 5d 23 55 00",
            .error = errc::invalid_container_type,
            .offset = 2,
        },
        {
            .id = "E31b",
            .input = "5b 24 7d 23 55 00",
            .error = errc::invalid_container_type,
            .offset = 2,
        },
        {
            .id = "E31c",
            .input = "5b 24 24 23 55 00",
            .error = errc::invalid_container_type,
            .offset = 2,
        },
        {
            .id = "E31d",
            .input = "5b 24 23 23 55 00",
            .error = errc::invalid_container_type,
            .offset = 2,
        },
        {
            .id = "E31e",
            .input = "5b 24 41 23 55 00",
            .error = errc::invalid_container_type,
            .offset = 2,
        },
        {.id = "E32", .input = "5b 23 55 01 55 01 5d", .error = errc::trailing_data, .offset = 6},
        {
            .id = "E33",
            .input = "7b 55 01 61 5b 23 55 00 5d 7d",
            .error = errc::unexpected_close,
            .offset = 8,
        },
        {.id = "E34", .input = "5b 24 5a 23 55 01 5a", .error = errc::trailing_data, .offset = 6},
        {.id = "E35", .input = "7b 53 55 01 61 54 7d", .error = errc::key_expected, .offset = 1},
        {.id = "E36", .input = "7b 55 01 61 7d", .error = errc::missing_value, .offset = 4},
        {.id = "E37a", .input = "5b 7d", .error = errc::unexpected_close, .offset = 1},
        {.id = "E37b", .input = "7b 5d", .error = errc::unexpected_close, .offset = 1},
        {.id = "E38", .input = "48 55 00", .error = errc::invalid_number, .offset = 3},
        {.id = "E39", .input = "48 55 02 2b 31", .error = errc::invalid_number, .offset = 3},
        {.id = "E40", .input = "48 55 02 30 31", .error = errc::invalid_number, .offset = 4},
        {.id = "E41", .input = "48 55 02 31 2e", .error = errc::invalid_number, .offset = 5},
        {.id = "E42", .input = "48 55 02 2e 35", .error = errc::invalid_number, .offset = 3},
        {
            .id = "E43",
            .input = "48 55 0a 2d 31 2e 39 33 2b 45 31 39 30",
            .error = errc::invalid_number,
            .offset = 8,
        },
        {.id = "E44", .input = "48 55 03 4e 61 4e", .error = errc::invalid_number, .offset = 3},
        {
            .id = "E45",
            .input = "48 55 08 49 6e 66 69 6e 69 74 79",
            .error = errc::invalid_number,
            .offset = 3,
        },
        {.id = "E46", .input = "48 55 03 20 31 20", .error = errc::invalid_number, .offset = 3},
        {.id = "E47", .input = "48 55 02 31 ff", .error = errc::invalid_number, .offset = 4},
        {.id = "E47b", .input = "48 55 02 31 65", .error = errc::invalid_number, .offset = 5},
        {
            .id = "E48",
            .input = "5b 24 5a 23 4c 7f ff ff ff ff ff ff ff",
            .error = errc::element_limit_exceeded,
            .offset = 4,
        },
        {
            .id = "E49",
            .input = "53 4c 7f ff ff ff ff ff ff ff",
            .error = errc::size_limit_exceeded,
            .offset = 1,
        },
        {
            .id = "E50",
            .input = "5b 23 6c 7f ff ff ff",
            .error = errc::element_limit_exceeded,
            .offset = 2,
        },
        {
            .id = "E51",
            .input = "5b 24 4c 23 6c 00 10 00 00",
            .error = errc::incomplete,
            .offset = 9,
        },
        {
            .id = "E52",
            .input = "53 4c 00 00 00 01 00 00 00 00",
            .error = errc::size_limit_exceeded,
            .offset = 1,
        },
        {.id = "E53", .input = deep, .error = errc::depth_limit_exceeded, .offset = 64},
        {.id = "E54", .input = "5a 5a", .error = errc::trailing_data, .offset = 1},
        {.id = "E55", .input = "5b 23 5b 55 02", .error = errc::invalid_length, .offset = 2},
        {.id = "E56", .input = "5b 24 55 23 55 01", .error = errc::incomplete, .offset = 6},
        {
            .id = "E57",
            .input = "7b 23 55 01 55 01 61 5a 7d",
            .error = errc::trailing_data,
            .offset = 8,
        },
        {.id = "E58", .input = "7b 55 01 61 5d", .error = errc::unexpected_close, .offset = 4},
        {.id = "E59", .input = "7b 23 55 01 7d", .error = errc::unexpected_close, .offset = 4},
        {.id = "E60", .input = "5b 23 55 01 5d", .error = errc::unexpected_close, .offset = 4},
        {.id = "E61", .input = "7b 55 01 61 24", .error = errc::invalid_marker, .offset = 4},
        {.id = "E62", .input = "7b 5a", .error = errc::key_expected, .offset = 1},
        // No-op rows that must fail.
        {.id = "N07", .input = "4e", .error = errc::incomplete, .offset = 1},
        {
            .id = "N08",
            .input = "5b 24 4e 23 55 02",
            .error = errc::invalid_container_type,
            .offset = 2,
        },
        {
            .id = "N09",
            .input = "5b 24 4e 23 55 00",
            .error = errc::invalid_container_type,
            .offset = 2,
        },
        {.id = "N10", .input = "53 4e 00", .error = errc::invalid_length, .offset = 1},
        {
            .id = "N11",
            .input = "5b 24 55 4e 23 55 01 05",
            .error = errc::missing_count,
            .offset = 3,
        },
        {
            .id = "N12",
            .input = "7b 24 55 23 55 01 4e 55 01 61 05",
            .error = errc::key_expected,
            .offset = 6,
        },
        {.id = "N19", .input = "5b 23 4e 55 01", .error = errc::invalid_length, .offset = 2},
        {.id = "N20", .input = "4e 4e", .error = errc::incomplete, .offset = 2},
    };
}

}  // namespace test

#endif  // WEBCPP_DATA_FORMATS_UBJSON_TEST_VECTORS_HPP
