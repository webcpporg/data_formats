// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull cursor: priming, next, skip, done, sticky failures, single and
// sequence framing, and the generic Wire pump over it.

#include "support/common.hpp"

#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace test;
namespace wire = webcpp::wire;

static_assert(wire::event_cursor<mp::cursor>);

void priming() {
    auto const input = hex("92 01 a1 61");
    mp::cursor c(input);
    BOOST_TEST(!c.done());
    BOOST_TEST(c.current().kind == mp::event_kind::begin_array);
    BOOST_TEST_EQ(c.current().size, 2u);
    BOOST_TEST(c.current().where == mp::position::root);
    error_code ec;
    c.next(ec);
    BOOST_TEST(!ec);
    BOOST_TEST(c.current().kind == mp::event_kind::integer);
    BOOST_TEST(c.current().where == mp::position::element);
    BOOST_TEST_EQ(c.current().depth, 1u);
    c.next(ec);
    BOOST_TEST(c.current().kind == mp::event_kind::str);
    BOOST_TEST_EQ(mp::as_text(c.current().data), "a");
    // The payload borrows the input itself.
    BOOST_TEST(c.current().data.data() == input.data() + 3);
    c.next(ec);
    BOOST_TEST(c.current().kind == mp::event_kind::end_array);
    BOOST_TEST_EQ(c.current().offset, 4u);
    c.next(ec);
    BOOST_TEST(!ec);
    BOOST_TEST(c.done());
    BOOST_TEST(!c.error());
    // Advancing a finished cursor changes nothing.
    c.next(ec);
    BOOST_TEST(!ec && c.done());
    BOOST_TEST_EQ(c.position(), 4u);
}

void priming_failure() {
    auto const input = hex("c1");
    error_code ec;
    mp::cursor c(input, ec);
    BOOST_TEST(ec == mp::errc::reserved_marker);
    BOOST_TEST(c.done());
    c.next(ec);
    BOOST_TEST(ec == mp::errc::reserved_marker);
    c.skip(ec);
    BOOST_TEST(ec == mp::errc::reserved_marker);
    mp::cursor const plain(input);
    BOOST_TEST(plain.done());
    BOOST_TEST(plain.error() == mp::errc::reserved_marker);
    BOOST_TEST_EQ(plain.error_offset(), 0u);
    // A clear code after a successful priming.
    auto const ok = hex("c0");
    mp::cursor const good(ok, ec);
    BOOST_TEST(!ec && !good.done());
}

void sticky_failure() {
    // Truncation inside a stable buffer is an error, never a silent end.
    auto const input = hex("92 01 92 02");
    mp::cursor c(input);
    error_code ec;
    std::vector<mp::event_kind> kinds;
    while (!c.done()) {
        kinds.push_back(c.current().kind);
        c.next(ec);
    }
    BOOST_TEST(ec == mp::errc::incomplete);
    BOOST_TEST_EQ(c.error_offset(), 2u);
    BOOST_TEST_EQ(kinds.size(), 2u);
    for (int i = 0; i < 3; ++i) {
        c.next(ec);
        BOOST_TEST(ec == mp::errc::incomplete);
    }
}

std::string skipping(std::string_view text, std::size_t at) {
    auto const input = hex(text);
    mp::cursor c(input);
    error_code ec;
    for (std::size_t i = 0; i < at; ++i) {
        c.next(ec);
    }
    c.skip(ec);
    if (ec) {
        return "error:" + ec.message();
    }
    if (c.done()) {
        return "done";
    }
    collector out;
    out.add(c.current());
    return out.events.front();
}

void skip() {
    // Skip the root container.
    BOOST_TEST_EQ(skipping("92 91 01 81 02 03", 0), "done");
    // Skip an element container: the cursor stands after its end.
    BOOST_TEST_EQ(skipping("93 91 01 81 02 92 03 04 05", 1), "e1@3 fixmap:{1");
    BOOST_TEST_EQ(skipping("93 91 01 81 02 92 03 04 05", 2), "e1@3 fixarr:]");
    // Skip a map value that is a nested container.
    BOOST_TEST_EQ(skipping("82 a1 61 92 91 01 02 a1 62 c0", 2), "k1@7 fixstr:s'62'");
    // Skip a key that is itself a map.
    BOOST_TEST_EQ(skipping("81 81 01 02 03", 1), "v1@4 pfix:3");
    // Skip a scalar and an empty container.
    BOOST_TEST_EQ(skipping("93 01 90 02", 1), "e1@2 fixarr:[0");
    BOOST_TEST_EQ(skipping("93 01 90 02", 2), "e1@3 pfix:2");
    // The last value of the root ends the cursor.
    BOOST_TEST_EQ(skipping("91 92 01 02", 1), "r0@4 fixarr:]");
    // A truncated subtree fails while skipping.
    BOOST_TEST_EQ(skipping("92 92 01", 1), "error:incomplete");
}

void framing() {
    auto const stream = hex("c0 01 a1 61 91 c3");
    auto const t = by_cursor(stream, mp::parse_options(), mp::framing::sequence);
    BOOST_TEST(!t.ec);
    BOOST_TEST_EQ(joined(t.events),
                  "r0@0 nil:nil r0@1 pfix:1 r0@2 fixstr:s'61' r0@4 fixarr:[1 e1@5 true:true "
                  "r0@6 fixarr:]");
    auto const single = by_cursor(stream);
    BOOST_TEST(single.ec == mp::errc::trailing_data);
    BOOST_TEST_EQ(single.offset, 1u);
    // An empty stream has no root; an empty document is incomplete.
    bytes const none;
    auto const empty_stream = by_cursor(none, mp::parse_options(), mp::framing::sequence);
    BOOST_TEST(!empty_stream.ec && empty_stream.events.empty());
    BOOST_TEST(by_cursor(none).ec == mp::errc::incomplete);
    // A truncated last root of a stream is incomplete at its first byte.
    auto const cut = hex("c0 92 01");
    auto const truncated = by_cursor(cut, mp::parse_options(), mp::framing::sequence);
    BOOST_TEST(truncated.ec == mp::errc::incomplete);
    BOOST_TEST_EQ(truncated.offset, 1u);
    // Budgets apply per root: three roots of two items each pass a budget of two.
    mp::parse_options o;
    o.max_items = 2;
    auto const roots = hex("91 01 91 02 91 03");
    BOOST_TEST(!by_cursor(roots, o, mp::framing::sequence).ec);
    o.max_input_bytes = 2;
    BOOST_TEST(!by_cursor(roots, o, mp::framing::sequence).ec);
    auto const bigger = hex("91 01 92 02 03");
    auto const over = by_cursor(bigger, o, mp::framing::sequence);
    BOOST_TEST(over.ec == mp::errc::input_limit_exceeded);
    BOOST_TEST_EQ(over.offset, 2u);
}

void reset_and_workspace() {
    auto const first = hex("91 01");
    auto const second = hex("81 a1 6b 92 01 02");
    mp::cursor c(first);
    error_code ec;
    c.next(ec);
    c.reset(second);
    BOOST_TEST(!c.done());
    BOOST_TEST(c.current().kind == mp::event_kind::begin_map);
    std::array<mp::parser_frame, 1> frames{};
    mp::cursor const shallow(first, mp::parser_workspace{frames});
    BOOST_TEST(!shallow.done());
    mp::cursor deep(second, mp::parser_workspace{frames});
    while (!deep.done()) {
        deep.next(ec);
    }
    BOOST_TEST(ec == mp::errc::workspace_exhausted);
    BOOST_TEST_EQ(deep.error_offset(), 3u);
}

/** A Wire visitor that prints map keys and counts the other events. */
struct key_printer {
    std::string keys{};
    std::size_t others{};

    wire::flow operator()(wire::event const& e, error_code& /*unused*/) {
        if (e.where != wire::position::key ||
            (e.kind == wire::event_kind::end_array || e.kind == wire::event_kind::end_map)) {
            ++others;
            return wire::flow::next;
        }
        if (e.kind == wire::event_kind::text) {
            keys += "\"" + std::string(wire::as_text(e.data)) + "\"";
        } else if (e.kind == wire::event_kind::integer) {
            keys += (e.negative ? "-" : "") + std::to_string(e.argument + (e.negative ? 1 : 0));
        } else {
            keys += "<" + std::to_string(static_cast<int>(e.kind)) + ">";
        }
        keys += ' ';
        return wire::flow::next;
    }
};

void wire_drive() {
    // {"a":[1,{"b":nil}], -3:{"c":true}, [] : 0}
    auto const input = hex("83 a1 61 92 01 81 a1 62 c0 fd 81 a1 63 c3 90 00");
    mp::cursor c(input);
    key_printer printer;
    error_code ec;
    auto const status = wire::drive(c, printer, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(status == wire::drive_status::completed);
    BOOST_TEST_EQ(printer.keys, "\"a\" \"b\" -3 \"c\" <0> ");
    BOOST_TEST(c.done());
    // The positions agree with Wire's own tracker.
    mp::cursor again(input);
    wire::position_tracker track;
    while (!again.done()) {
        wire::event const mine = again.current();
        wire::event theirs = mine;
        track.annotate(theirs);
        BOOST_TEST(mine.where == theirs.where);
        BOOST_TEST_EQ(mine.depth, theirs.depth);
        again.next(ec);
    }
    // flow::skip consumes a subtree through the cursor's own skip.
    mp::cursor skipper(input);
    std::size_t delivered = 0;
    auto skip_arrays = [&](wire::event const& e, error_code&) {
        ++delivered;
        return e.kind == wire::event_kind::begin_array ? wire::flow::skip : wire::flow::next;
    };
    BOOST_TEST(wire::drive(skipper, skip_arrays, ec) == wire::drive_status::completed);
    // 18 events in all; the array [1,{"b":nil}] hides 6 and [] hides 1.
    BOOST_TEST_EQ(delivered, 18u - 7u);
    // A visitor stop resumes without redelivery.
    mp::cursor stopper(input);
    std::size_t seen = 0;
    auto stop_each = [&](wire::event const&, error_code&) {
        ++seen;
        return wire::flow::stop;
    };
    std::size_t rounds = 0;
    while (wire::drive(stopper, stop_each, ec) == wire::drive_status::stopped) {
        ++rounds;
    }
    BOOST_TEST_EQ(seen, 18u);
    BOOST_TEST_EQ(rounds, 18u);
    // A malformed input fails the pump with the native code.
    auto const bad = hex("92 01 c1");
    mp::cursor failing(bad);
    key_printer quiet;
    BOOST_TEST(wire::drive(failing, quiet, ec) == wire::drive_status::failed);
    BOOST_TEST(ec == mp::errc::reserved_marker);
}

void wire_projection() {
    // Integers keep their sign, floats their width and bits, ext its signed type.
    auto const input = hex("95 d3 80 00 00 00 00 00 00 00 ca 7f 80 00 01 c3 d4 fe 01 c4 01 aa");
    mp::cursor c(input);
    error_code ec;
    std::vector<wire::event> events;
    while (!c.done()) {
        events.push_back(c.current());
        c.next(ec);
    }
    if (!BOOST_TEST_EQ(events.size(), 7u)) {
        return;
    }
    BOOST_TEST(events[1].kind == wire::event_kind::integer && events[1].negative);
    BOOST_TEST_EQ(events[1].argument, 0x7fffffffffffffffULL);
    BOOST_TEST(*wire::to_integer<std::int64_t>(events[1]) == INT64_MIN);
    BOOST_TEST_EQ(static_cast<unsigned>(events[2].width), 32u);
    BOOST_TEST_EQ(events[2].argument, 0x7f800001ULL);
    BOOST_TEST(events[3].kind == wire::event_kind::boolean && events[3].argument == 1);
    BOOST_TEST(events[4].kind == wire::event_kind::extension);
    BOOST_TEST_EQ(events[4].subtype, -2);
    BOOST_TEST(events[5].kind == wire::event_kind::bytes);
    BOOST_TEST_EQ(*events[5].count, 1u);
    BOOST_TEST(events[0].kind == wire::event_kind::begin_array && *events[0].count == 5);
}

}  // namespace

int main() {
    priming();
    priming_failure();
    sticky_failure();
    skip();
    framing();
    reset_and_workspace();
    wire_drive();
    wire_projection();
    return boost::report_errors();
}
