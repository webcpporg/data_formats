// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Normative coverage of UBJSON Draft 12: every marker and construct, the
// vectors of the specification checklist (V, N and E rows of spec-ubjson
// section 15) and the no-op placement matrix. Each input goes through the
// parser, the cursor and the views, which must agree with the expected trace
// or with the expected error and byte offset.

#include "vectors.hpp"

#include <algorithm>
#include <print>
#include <string>
#include <vector>

namespace {

using namespace test;

void check_valid(valid_case const& c) {
    auto const in = hex(c.input);
    auto const p = parse_whole(in);
    auto const k = cursor_whole(in);
    auto const v = view_whole(in);
    if (!BOOST_TEST(!p.error) || !BOOST_TEST(!k.error) || !BOOST_TEST(!v.error)) {
        std::println("{}: {} {} {}", c.id, p.error.message(), k.error.message(), v.error.message());
    }
    BOOST_TEST_EQ(p.trace, c.trace);
    BOOST_TEST_EQ(k.trace, c.trace);
    BOOST_TEST_EQ(v.trace, c.trace);
    // A completed root leaves its suffix to the caller; only no-op bytes may follow.
    BOOST_TEST(p.consumed <= in.size());
    BOOST_TEST(std::all_of(in.begin() + static_cast<std::ptrdiff_t>(p.consumed), in.end(),
                           [](std::byte b) { return b == std::byte{0x4e}; }));
}

void check_invalid(invalid_case const& c) {
    auto const in = hex(c.input);
    auto const k = cursor_whole(in);
    auto const v = view_whole(in);
    auto const p = parse_whole(in);
    if (!BOOST_TEST(k.error == c.error) || !BOOST_TEST_EQ(k.offset, c.offset)) {
        std::println("{} cursor: {} at {}", c.id, k.error.message(), k.offset);
    }
    if (!BOOST_TEST(v.error == c.error) || !BOOST_TEST_EQ(v.offset, c.offset)) {
        std::println("{} view: {} at {}", c.id, v.error.message(), v.offset);
    }
    if (c.error == errc::trailing_data) {
        // The parser stops after one root and leaves the suffix to the caller.
        BOOST_TEST(!p.error);
        BOOST_TEST_EQ(p.consumed, c.offset);
    } else if (!BOOST_TEST(p.error == c.error) || !BOOST_TEST_EQ(p.offset, c.offset)) {
        std::println("{} parser: {} at {}", c.id, p.error.message(), p.offset);
    }
}

void depth_boundary() {
    // Exactly max_depth containers are accepted.
    std::string ok;
    for (int i = 0; i < 64; ++i) {
        ok += "5b ";
    }
    for (int i = 0; i < 64; ++i) {
        ok += "5d ";
    }
    auto const in = hex(ok);
    BOOST_TEST(!parse_whole(in).error);
    BOOST_TEST(!cursor_whole(in).error);
    BOOST_TEST(!view_whole(in).error);
    ub::parse_options flat;
    flat.limits.max_depth = 0;
    BOOST_TEST(parse_whole(hex("5a"), flat).trace == "Z");
    BOOST_TEST(cursor_whole(hex("5b 5d"), flat).error == errc::depth_limit_exceeded);
}

void markers_outside_the_grammar() {
    // Every byte that is not a value marker fails at a value position.
    for (int b = 0; b < 256; ++b) {
        auto const m = static_cast<ub::marker>(b);
        std::vector<std::byte> in{static_cast<std::byte>(b)};
        auto const r = cursor_whole(in);
        if (ub::is_value_marker(m)) {
            BOOST_TEST(r.error != errc::invalid_marker);
        } else if (m == ub::marker::array_end || m == ub::marker::object_end) {
            BOOST_TEST(r.error == errc::unexpected_close);
        } else if (m == ub::marker::noop) {
            BOOST_TEST(r.error == errc::incomplete);
        } else {
            BOOST_TEST(r.error == errc::invalid_marker);
        }
        // The same byte as an optimized type.
        auto typed = hex("5b 24");
        typed.push_back(static_cast<std::byte>(b));
        auto const tail = hex("23 55 00");
        typed.insert(typed.end(), tail.begin(), tail.end());
        auto const t = cursor_whole(typed);
        BOOST_TEST_EQ(!t.error, ub::is_value_marker(m));
        // The same byte as a length marker.
        std::vector<std::byte> length{
            std::byte{0x53}, static_cast<std::byte>(b),
            std::byte{0},    std::byte{0},
            std::byte{0},    std::byte{0},
            std::byte{0},    std::byte{0},
            std::byte{0},    std::byte{0},
        };
        auto const l = cursor_whole(length);
        if (ub::is_integer_marker(m)) {
            BOOST_TEST(l.error == errc::trailing_data || !l.error);
        } else {
            BOOST_TEST(l.error == errc::invalid_length);
        }
    }
}

/** Decoder rows of the jsoncons 1.10.0 comparison (spec-ubjson section 12).
    Each check pins this library's behavior where jsoncons differs. */
void jsoncons_differences() {
    using ub::errc;
    auto const error = [](std::string const& h) { return cursor_whole(hex(h)); };
    // J2: no-op bytes before the root are skipped and the value is read.
    BOOST_TEST_EQ(error("4e 4e 5a").trace, "Z");
    // J3: a no-op in a counted array does not consume an element.
    BOOST_TEST_EQ(error("5b 23 55 02 4e 55 01 55 02").trace, "[#2 U1 U2 ]");
    // J4: a no-op between a key and its value is skipped; the value is still read.
    BOOST_TEST_EQ(error("7b 55 01 61 4e 54 7d").trace, "{ K\"a\" T }");
    // J5: a no-op at a key position is skipped.
    BOOST_TEST_EQ(error("7b 4e 55 01 61 54 7d").trace, "{ K\"a\" T }");
    // J6: the optimized type is validated when the header is read, even for count 0.
    BOOST_TEST(error("5b 24 41 23 55 00").error == errc::invalid_container_type);
    // J7: no-op is not a container type (Draft 12 repository text).
    BOOST_TEST(error("5b 24 4e 23 55 02").error == errc::invalid_container_type);
    // J11: H text must be a JSON number; jsoncons accepts any text.
    BOOST_TEST(error("48 55 03 61 62 63").error == errc::invalid_number);
    BOOST_TEST(error("48 55 00").error == errc::invalid_number);
    BOOST_TEST(error("48 55 02 30 31").error == errc::invalid_number);
    // J15: bytes after the root other than no-op are an error; jsoncons ignores them.
    BOOST_TEST(error("5a 5a").error == errc::trailing_data);
    // J22: a typed uint8 array is available as binary, and also as an array of integers.
    auto const bin = hex("5b 24 55 23 55 02 01 02");
    auto doc = ub::parse_view(bin);
    BOOST_TEST(doc && doc->root().as_binary()->size() == 2u);
    BOOST_TEST(doc && *doc->root().at(1)->as_integer<int>() == 2);
}

void errors() {
    auto const& cat = ub::ubjson_category();
    BOOST_TEST_EQ(std::string(cat.name()), "webcpp.ubjson");
    BOOST_TEST_EQ(ub::make_error_code(ub::errc::invalid_marker).message(), "invalid_marker");
    BOOST_TEST_EQ(ub::make_error_code(ub::errc::sink_rejected).message(), "sink_rejected");
    BOOST_TEST_EQ(cat.message(36), "unknown ubjson error");
    BOOST_TEST_EQ(cat.message(-1), "unknown ubjson error");
    code const ec = ub::errc::incomplete;
    BOOST_TEST(&ec.category() == &cat);
    BOOST_TEST(ec == ub::errc::incomplete);
    BOOST_TEST(ec != webcpp::wire::errc::incomplete);
}

}  // namespace

int main() {
    for (auto const& c : valid_cases()) {
        check_valid(c);
    }
    for (auto const& c : invalid_cases()) {
        check_invalid(c);
    }
    depth_boundary();
    markers_outside_the_grammar();
    jsoncons_differences();
    errors();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
