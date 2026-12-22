// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull cursor: priming, next, skip, done, sticky failure, single and
// sequence framing, the projection onto Wire events, and generic Wire
// algorithms (drive with a key-printing visitor, the UBJSON typed reader)
// run over it.

#include "vectors.hpp"

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>

#include <boost/describe.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace model {
struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))
}  // namespace model
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace {

using namespace test;
namespace wire = webcpp::wire;

static_assert(wire::event_cursor<ub::cursor>);
static_assert(std::convertible_to<ub::event, wire::event>);

void priming() {
    auto const in = hex("5b 55 01 5d");
    ub::cursor const c(in);
    BOOST_TEST(!c.done());
    BOOST_TEST(c.current().kind == ub::event_kind::array_begin);
    code ec;
    auto const bad_in = hex("41");
    ub::cursor const bad(bad_in, ec);
    BOOST_TEST(ec == ub::errc::invalid_marker);
    BOOST_TEST(bad.done());
    BOOST_TEST_EQ(bad.error_offset(), 0u);
    code fine;
    ub::cursor const good(in, fine);
    BOOST_TEST(!fine);
    BOOST_TEST(!good.done());
}

void next_and_done() {
    auto const in = hex("7b 55 01 61 5b 23 55 02 69 ff 53 55 01 62 7d");
    ub::cursor c(in);
    std::vector<std::string> seen;
    code ec;
    while (!c.done()) {
        seen.push_back(token(c.current()));
        c.next(ec);
        BOOST_TEST(!ec);
    }
    BOOST_TEST((seen == std::vector<std::string>{"{", "K\"a\"", "[#2", "i-1", "S\"b\"", "]", "}"}));
    // Exhaustion is stable and is not an error.
    c.next(ec);
    BOOST_TEST(!ec);
    BOOST_TEST(c.done());
    BOOST_TEST(!c.error());
}

void offsets_and_positions() {
    auto const in = hex("4e 7b 55 01 61 5b 24 55 23 55 02 07 08 7d");
    ub::cursor c(in);
    code ec;

    struct row {
        ub::event_kind kind;
        std::size_t begin, payload, end;
        wire::position where;
        std::uint32_t depth;
        bool typed;
    };

    using k = ub::event_kind;
    using p = wire::position;
    std::vector<row> const want{
        {
            .kind = k::object_begin,
            .begin = 1,
            .payload = 2,
            .end = 2,
            .where = p::root,
            .depth = 0,
            .typed = false,
        },
        {
            .kind = k::key,
            .begin = 2,
            .payload = 4,
            .end = 5,
            .where = p::key,
            .depth = 1,
            .typed = true,
        },
        {
            .kind = k::array_begin,
            .begin = 5,
            .payload = 11,
            .end = 11,
            .where = p::value,
            .depth = 1,
            .typed = false,
        },
        {
            .kind = k::integer,
            .begin = 11,
            .payload = 11,
            .end = 12,
            .where = p::element,
            .depth = 2,
            .typed = true,
        },
        {
            .kind = k::integer,
            .begin = 12,
            .payload = 12,
            .end = 13,
            .where = p::element,
            .depth = 2,
            .typed = true,
        },
        {
            .kind = k::array_end,
            .begin = 5,
            .payload = 13,
            .end = 13,
            .where = p::value,
            .depth = 1,
            .typed = false,
        },
        {
            .kind = k::object_end,
            .begin = 1,
            .payload = 14,
            .end = 14,
            .where = p::root,
            .depth = 0,
            .typed = false,
        },
    };
    for (auto const& w : want) {
        if (!BOOST_TEST(!c.done())) {
            return;
        }
        auto const& e = c.current();
        BOOST_TEST(e.kind == w.kind);
        BOOST_TEST_EQ(e.begin, w.begin);
        BOOST_TEST_EQ(e.payload, w.payload);
        BOOST_TEST_EQ(e.end, w.end);
        BOOST_TEST(e.where == w.where);
        BOOST_TEST_EQ(e.depth, w.depth);
        BOOST_TEST_EQ(e.typed, w.typed);
        c.next(ec);
    }
    BOOST_TEST(c.done());
    BOOST_TEST(!ec);
}

void skipping() {
    // Skip a nested array, a typed fixed-size array (in bulk) and a scalar.
    auto const in = hex("5b 5b 55 01 5b 5d 5d 5b 24 49 23 55 03 00 01 00 02 00 03 55 09 5a 5d");
    ub::cursor c(in);
    code ec;
    c.next(ec);
    BOOST_TEST_EQ(token(c.current()), "[");
    c.skip(ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(token(c.current()), "[$I#3");
    c.skip(ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(token(c.current()), "U9");
    c.skip(ec);
    BOOST_TEST_EQ(token(c.current()), "Z");
    c.next(ec);
    BOOST_TEST_EQ(token(c.current()), "]");
    c.next(ec);
    BOOST_TEST(c.done());
    BOOST_TEST(!ec);
    // Skipping the root completes the cursor.
    ub::cursor whole(in);
    whole.skip(ec);
    BOOST_TEST(!ec);
    BOOST_TEST(whole.done());
    // A failure inside the skipped subtree is reported by skip.
    auto const broken_in = hex("5b 5b 41 5d 5d");
    ub::cursor broken(broken_in);
    broken.skip(ec);
    BOOST_TEST(ec == ub::errc::invalid_marker);
    BOOST_TEST(broken.done());
    // Bulk skipping still validates char elements.
    auto const chars_in = hex("5b 24 43 23 55 02 61 80");
    ub::cursor chars(chars_in);
    chars.skip(ec);
    BOOST_TEST(ec == ub::errc::invalid_char);
    BOOST_TEST_EQ(chars.error_offset(), 7u);
}

void sticky_failure() {
    auto const c_in = hex("5b 55 01 41 5d");
    ub::cursor c(c_in);
    code ec;
    c.next(ec);
    BOOST_TEST(!ec);
    c.next(ec);
    BOOST_TEST(ec == ub::errc::invalid_marker);
    BOOST_TEST(c.done());
    BOOST_TEST_EQ(c.error_offset(), 3u);
    for (int i = 0; i < 3; ++i) {
        code again;
        c.next(again);
        BOOST_TEST(again == ub::errc::invalid_marker);
        c.skip(again);
        BOOST_TEST(again == ub::errc::invalid_marker);
    }
}

void framing() {
    // A sequence: roots with no-op bytes between and around them.
    auto const seq = hex("4e 5a 4e 55 01 4e 4e 5b 5d 4e");
    auto const r = cursor_whole(seq, {}, ub::framing::sequence);
    BOOST_TEST(!r.error);
    BOOST_TEST_EQ(r.trace, "Z U1 [ ]");
    // Offsets stay absolute across roots.
    ub::cursor c(seq, {}, ub::framing::sequence);
    code ec;
    c.next(ec);
    BOOST_TEST_EQ(c.current().begin, 3u);
    // Empty input and no-op bytes only: an empty sequence, a truncated single root.
    BOOST_TEST(!cursor_whole({}, {}, ub::framing::sequence).error);
    BOOST_TEST(!cursor_whole(hex("4e 4e"), {}, ub::framing::sequence).error);
    BOOST_TEST(cursor_whole({}).error == ub::errc::incomplete);
    BOOST_TEST(cursor_whole(hex("4e 4e")).error == ub::errc::incomplete);
    // A truncated later root is incomplete, not the end of the sequence.
    auto const t = cursor_whole(hex("5a 5b 55"), {}, ub::framing::sequence);
    BOOST_TEST(t.error == ub::errc::incomplete);
    BOOST_TEST_EQ(t.offset, 3u);
    BOOST_TEST_EQ(t.trace, "Z [");
    // Two roots under single framing are trailing data.
    auto const s = cursor_whole(hex("5a 4e 5a"));
    BOOST_TEST(s.error == ub::errc::trailing_data);
    BOOST_TEST_EQ(s.offset, 2u);
    BOOST_TEST_EQ(s.trace, "Z");
    // Each root has its own budgets in a sequence.
    ub::parse_options small;
    small.limits.max_document_size = 2;
    BOOST_TEST(!cursor_whole(hex("55 01 55 02 55 03"), small, ub::framing::sequence).error);
    BOOST_TEST(cursor_whole(hex("55 01 53 55 00"), small, ub::framing::sequence).error ==
               ub::errc::document_limit_exceeded);
}

/** Prints every key with its depth: the generic algorithm under test. */
struct key_printer {
    std::string out;

    wire::flow operator()(wire::event const& e, code& /*ec*/) {
        if (e.where == wire::position::key) {
            out += std::string(wire::as_text(e.data)) + "@" + std::to_string(e.depth) + " ";
        }
        return wire::flow::next;
    }
};

void drive() {
    // {"a":[1,{"b":null}],"c":"x","d":[$U#2 7 8]}
    auto const in =
        hex("7b 55 01 61 5b 55 01 7b 55 01 62 5a 7d 5d 55 01 63 53 55 01 78 "
            "55 01 64 5b 24 55 23 55 02 07 08 7d");
    ub::cursor c(in);
    key_printer v;
    code ec;
    BOOST_TEST(wire::drive(c, v, ec) == wire::drive_status::completed);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(v.out, "a@1 b@3 c@1 d@1 ");
    // flow::skip on a begin event consumes the subtree through the cursor's skip.
    ub::cursor again(in);
    std::size_t delivered = 0;
    auto skipper = [&](wire::event const& e, code&) {
        ++delivered;
        return e.kind == wire::event_kind::begin_array && e.depth == 1 ? wire::flow::skip
                                                                       : wire::flow::next;
    };
    BOOST_TEST(wire::drive(again, skipper, ec) == wire::drive_status::completed);
    BOOST_TEST_EQ(delivered, 8u);
    // A cursor failure is the pump's failure.
    auto const broken_in = hex("7b 55 01 61 41");
    ub::cursor broken(broken_in);
    key_printer w;
    BOOST_TEST(wire::drive(broken, w, ec) == wire::drive_status::failed);
    BOOST_TEST(ec == ub::errc::invalid_marker);
}

void wire_projection() {
    auto const first = [](std::string const& h) {
        static std::vector<bytes> keep;
        keep.push_back(hex(h));
        return ub::cursor(keep.back()).wire_event();
    };
    auto const n = first("69 80");
    BOOST_TEST(n.kind == wire::event_kind::integer);
    BOOST_TEST(n.negative);
    BOOST_TEST_EQ(n.argument, 127u);
    auto const f = first("64 3f 80 00 00");
    BOOST_TEST(f.kind == wire::event_kind::floating);
    BOOST_TEST_EQ(f.width, 32);
    BOOST_TEST_EQ(f.argument, 0x3f800000u);
    BOOST_TEST_EQ(f.number, 1.0);
    // A signaling NaN widens to double without being quieted.
    auto const snan = first("64 7f a0 00 01");
    BOOST_TEST_EQ(snan.argument, 0x7fa00001u);
    BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(snan.number), 0x7ff4000020000000ULL);
    auto const ch = first("43 61");
    BOOST_TEST(ch.kind == wire::event_kind::text);
    BOOST_TEST_EQ(wire::as_text(ch.data), "a");

    // An integral H is a generic integer from -2^64 to 2^64-1, so every
    // consumer converts it like the integers of other formats; beyond that
    // range it is a decimal with its spelling.
    struct integral_case {
        char const* in;
        bool negative;
        std::uint64_t argument;
    };

    auto const integers = std::to_array<integral_case>({
        {.in = "48 55 01 35", .negative = false, .argument = 5},
        {.in = "48 55 02 2d 30", .negative = false, .argument = 0},
        {.in = "48 55 02 2d 31", .negative = true, .argument = 0},
        {
            .in = "48 55 13 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 30 38",
            .negative = false,
            .argument = 9223372036854775808ULL,
        },
        {
            .in = "48 55 14 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 35",
            .negative = false,
            .argument = 18446744073709551615ULL,
        },
        {
            .in = "48 55 15 2d 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 36",
            .negative = true,
            .argument = 18446744073709551615ULL,
        },
    });
    for (auto const& c : integers) {
        auto const e = first(c.in);
        BOOST_TEST(e.kind == wire::event_kind::integer);
        BOOST_TEST_EQ(e.negative, c.negative);
        BOOST_TEST_EQ(e.argument, c.argument);
        BOOST_TEST_EQ(e.data.size(), 0u);
        BOOST_TEST(!e.count);
        BOOST_TEST_EQ(e.subtype, 0);
    }
    // Wire's generic conversion reads "-0" into an unsigned type, as the UBJSON binding does.
    auto const zero = wire::to_integer<std::uint32_t>(first("48 55 02 2d 30"));
    BOOST_TEST(zero.has_value() && *zero == 0u);
    auto const decimals = std::to_array<std::array<char const*, 2>>({
        {
            "48 55 14 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 36",
            "18446744073709551616",
        },
        {
            "48 55 15 2d 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 37",
            "-18446744073709551617",
        },
    });
    for (auto const& d : decimals) {
        auto const e = first(d[0]);
        BOOST_TEST(e.kind == wire::event_kind::decimal);
        BOOST_TEST_EQ(wire::as_text(e.data), d[1]);
        BOOST_TEST(e.count && *e.count == std::string_view(d[1]).size());
        BOOST_TEST(wire::to_integer<std::int64_t>(e).error() == wire::errc::type_mismatch);
    }
    auto const frac = first("48 55 03 31 2e 35");
    BOOST_TEST(frac.kind == wire::event_kind::native);
    BOOST_TEST_EQ(frac.subtype, 'H');
    BOOST_TEST_EQ(wire::as_text(frac.data), "1.5");
    auto arr = first("5b 24 55 23 55 02 01 02");
    BOOST_TEST(arr.kind == wire::event_kind::begin_array);
    BOOST_TEST(arr.count && *arr.count == 2u);
    BOOST_TEST_EQ(arr.subtype, 'U');
    auto const open = first("7b 7d");
    BOOST_TEST(open.kind == wire::event_kind::begin_map);
    BOOST_TEST(!open.count);
    auto const t = first("54");
    BOOST_TEST(t.kind == wire::event_kind::boolean);
    BOOST_TEST_EQ(t.argument, 1u);
}

void typed_input() {
    // [{"name":"demo","length":42}] as a counted array of an unsized object.
    auto const in =
        hex("5b 23 55 01 7b 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 06 6c 65 6e 67 "
            "74 68 55 2a 7d");
    ub::cursor c(in);
    std::vector<model::file_entry> out;
    ub::adapters::typed_reader<std::vector<model::file_entry>> reader(out);
    code ec;
    BOOST_TEST(wire::drive(c, reader, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec);
    BOOST_TEST(reader.done());
    BOOST_TEST((out == std::vector<model::file_entry>{{"demo", 42}}));
}

#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
void throwing() {
    auto const c_in = hex("5b 41");
    ub::cursor c(c_in);
    BOOST_TEST_THROWS(c.next(), boost::system::system_error);
    auto const d_in = hex("5b 5b 41");
    ub::cursor d(d_in);
    BOOST_TEST_THROWS(d.skip(), boost::system::system_error);
    auto const e_in = hex("5b 5d");
    ub::cursor e(e_in);
    e.next();
    e.next();
    BOOST_TEST(e.done());
}
#endif

}  // namespace

int main() {
    priming();
    next_and_done();
    offsets_and_positions();
    skipping();
    sticky_failure();
    framing();
    drive();
    wire_projection();
    typed_input();
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    throwing();
#endif
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
