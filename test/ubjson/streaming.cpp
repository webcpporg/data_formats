// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The push parser under arbitrary fragmentation: every two-way split and
// every truncation of every fixture, one-byte and empty writes, the suffix
// after a completed root, reset, sticky errors, explicit fail and handler
// failures. Fragments of strings, keys and numbers concatenate to the
// logical payload (the recorder checks every fragment). Also the raw
// on_event hook (no-op bytes included, named callbacks bypassed) and the
// paused() hook.

#include "vectors.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <print>
#include <string>
#include <system_error>
#include <vector>

namespace {

using namespace test;

/** Feed chunks in order; the last one is final. Stops after a completed root. */
outcome parse_chunks(ub::byte_view in, std::vector<std::size_t> const& cuts,
                     bool empty_writes = false) {
    parser p(ub::parse_options{});
    outcome o;
    std::size_t at = 0;
    for (std::size_t i = 0; i <= cuts.size(); ++i) {
        auto const stop = i < cuts.size() ? cuts[i] : in.size();
        bool const more = i < cuts.size();
        if (empty_writes) {
            auto const n = p.write_some(true, ub::byte_view{}, o.error);
            BOOST_TEST_EQ(n, 0u);
            if (o.error) {
                break;
            }
        }
        auto const n = p.write_some(more, in.subspan(at, stop - at), o.error);
        if (o.error || p.done()) {
            o.consumed = at + n;
            break;
        }
        // An unfinished root consumes everything it is given.
        BOOST_TEST_EQ(n, stop - at);
        at = stop;
        o.consumed = at;
    }
    o.trace = p.handler().t.str();
    o.offset = p.error_offset();
    BOOST_TEST(p.handler().begins == 1 || (o.error && p.handler().begins <= 1));
    return o;
}

void same(outcome const& a, outcome const& b, char const* id, char const* how) {
    bool ok = BOOST_TEST_EQ(a.trace, b.trace);
    ok = BOOST_TEST(a.error == b.error) && ok;
    ok = BOOST_TEST_EQ(a.offset, b.offset) && ok;
    ok = BOOST_TEST_EQ(a.consumed, b.consumed) && ok;
    if (!ok) {
        std::println("{} ({}): {} / {}", id, how, a.error.message(), b.error.message());
    }
}

void every_split(char const* id, ub::byte_view in) {
    auto const whole = parse_whole(in);
    for (std::size_t k = 0; k <= in.size(); ++k) {
        same(parse_chunks(in, {k}), whole, id, "split");
    }
    std::vector<std::size_t> bytewise;
    for (std::size_t k = 1; k < in.size(); ++k) {
        bytewise.push_back(k);
    }
    same(parse_chunks(in, bytewise), whole, id, "one byte");
    same(parse_chunks(in, bytewise, true), whole, id, "empty writes");
    // A final empty write after every byte was given as non-final.
    std::vector<std::size_t> trailing = bytewise;
    trailing.push_back(in.size());
    same(parse_chunks(in, trailing), whole, id, "final empty");
}

void every_truncation(char const* id, ub::byte_view in) {
    auto const whole = parse_whole(in);
    if (whole.error) {
        return;
    }
    for (std::size_t k = 0; k < whole.consumed; ++k) {
        auto const r = parse_whole(in.first(k));
        if (!BOOST_TEST(r.error == ub::errc::incomplete) || !BOOST_TEST_EQ(r.offset, k)) {
            std::println("{} truncated at {}: {} at {}", id, k, r.error.message(), r.offset);
        }
    }
}

void fixtures() {
    for (auto const& c : valid_cases()) {
        auto const in = hex(c.input);
        every_split(c.id, in);
        every_truncation(c.id, in);
    }
    for (auto const& c : invalid_cases()) {
        every_split(c.id, hex(c.input));
    }
}

void mixed_widths() {
    // Count, key and text lengths may use wider markers than required.
    auto const input =
        hex("7b 23 4c 00 00 00 00 00 00 00 02 "
            "6c 00 00 00 01 61 53 49 00 04 74 65 78 74 "
            "55 01 62 4c ff ff ff ff ff ff ff fe");
    auto const result = parse_whole(input);
    BOOST_TEST(!result.error);
    BOOST_TEST_EQ(result.trace, R"({#2 K"a" S"text" K"b" L-2 })");
    every_split("mixed widths", input);
    every_truncation("mixed widths", input);
}

void short_strings() {
    // Every byte matters, including the overlap of the two ASCII reads.
    for (std::size_t n = 3; n <= 17; ++n) {
        bytes input{std::byte{'S'}, std::byte{'U'}, static_cast<std::byte>(n)};
        input.resize(3 + n, std::byte{'a'});
        BOOST_TEST(!parse_whole(input).error);
        for (std::size_t i = 3; i < input.size(); ++i) {
            input[i] = std::byte{0xff};
            auto const result = parse_whole(input);
            BOOST_TEST(result.error == ub::errc::invalid_utf8);
            BOOST_TEST_EQ(result.offset, i);
            BOOST_TEST_EQ(result.consumed, i);
            input[i] = std::byte{'a'};
        }
    }
}

void interrupted_utf8() {
    // A short ASCII fragment cannot interrupt a multibyte sequence.
    auto const input = hex("53 55 0a c3 61 62 63 64 65 66 67 68 a9");
    auto const result = parse_chunks(input, {4, 12});
    BOOST_TEST(result.error == ub::errc::invalid_utf8);
    BOOST_TEST_EQ(result.offset, 4u);
    BOOST_TEST_EQ(result.consumed, 4u);
}

void fragments() {
    // A string split inside its payload and inside a multibyte character.
    auto const in = hex("53 55 07 61 e2 82 ac 62 c3 a9");
    for (std::size_t k = 1; k < in.size(); ++k) {
        parser p(ub::parse_options{});
        code ec;
        BOOST_TEST_EQ(p.write_some(true, ub::byte_view(in).first(k), ec), k);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(p.write_some(false, ub::byte_view(in).subspan(k), ec), in.size() - k);
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
        BOOST_TEST_EQ(p.handler().t.str(), "S\"a\\xe2\\x82\\xacb\\xc3\\xa9\"");
    }
    // An invalid byte after a delivered fragment is still reported at its offset.
    auto const bad = hex("53 55 03 61 62 ff");
    parser p(ub::parse_options{});
    code ec;
    BOOST_TEST_EQ(p.write_some(true, ub::byte_view(bad).first(5), ec), 5u);
    BOOST_TEST(!ec);
    p.write_some(false, ub::byte_view(bad).subspan(5), ec);
    BOOST_TEST(ec == ub::errc::invalid_utf8);
    BOOST_TEST_EQ(p.error_offset(), 5u);
}

/** Receives native events through on_event; the inherited named callbacks
    record into the trace and count no-op bytes, so they must stay silent. */
struct raw : recorder {
    std::vector<ub::event> events;
    std::string text_seen;
    std::size_t pause_every{};

    bool on_event(ub::event const& e, code& /*ec*/) {
        events.push_back(e);
        if (e.kind == ub::event_kind::string || e.kind == ub::event_kind::key) {
            text_seen.append(ub::as_text(e.data));
        }
        return true;
    }

    [[nodiscard]] bool paused() const {
        return pause_every != 0 && events.size() % pause_every == 0;
    }
};

void raw_events() {
    // No-op bytes before the root, at a key position and between a key and its value.
    auto const in = hex("4e 7b 4e 55 01 61 4e 53 55 02 68 69 7d 4e");

    struct expected {
        ub::event_kind kind;
        webcpp::wire::position where;
        std::uint32_t depth;
        std::size_t begin;
        std::size_t end;
    };
    using enum ub::event_kind;
    using webcpp::wire::position;
    auto const want = std::to_array<expected>({
        {.kind = noop, .where = position::root, .depth = 0, .begin = 0, .end = 1},
        {.kind = object_begin, .where = position::root, .depth = 0, .begin = 1, .end = 2},
        {.kind = noop, .where = position::key, .depth = 1, .begin = 2, .end = 3},
        {.kind = key, .where = position::key, .depth = 1, .begin = 3, .end = 6},
        {.kind = noop, .where = position::value, .depth = 1, .begin = 6, .end = 7},
        {.kind = string, .where = position::value, .depth = 1, .begin = 7, .end = 12},
        {.kind = object_end, .where = position::root, .depth = 0, .begin = 1, .end = 13},
    });
    ub::basic_parser<raw> p(ub::parse_options{});
    code ec;
    // The root ends the write; the no-op after it is left to the caller.
    BOOST_TEST_EQ(p.write_some(false, in, ec), in.size() - 1);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    auto const& h = p.handler();
    BOOST_TEST_EQ(h.t.str(), "");
    BOOST_TEST_EQ(h.noops, 0u);
    BOOST_TEST_EQ(h.begins, 1u);
    BOOST_TEST_EQ(h.ends, 1u);
    BOOST_TEST_EQ(h.text_seen, "ahi");
    if (BOOST_TEST_EQ(h.events.size(), std::size(want))) {
        for (std::size_t i = 0; i < std::size(want); ++i) {
            auto const& e = h.events[i];
            BOOST_TEST(e.kind == want[i].kind);
            BOOST_TEST(e.where == want[i].where);
            BOOST_TEST_EQ(e.depth, want[i].depth);
            BOOST_TEST_EQ(e.begin, want[i].begin);
            BOOST_TEST_EQ(e.end, want[i].end);
            BOOST_TEST(!e.partial);
        }
    }
    // One-byte writes deliver fragments, and every no-op still arrives.
    ub::basic_parser<raw> q(ub::parse_options{});
    for (std::size_t i = 0; i + 1 < in.size() && !ec && !q.done(); ++i) {
        q.write_some(true, ub::byte_view(in).subspan(i, 1), ec);
    }
    BOOST_TEST(!ec);
    BOOST_TEST(q.done());
    BOOST_TEST_EQ(q.handler().text_seen, "ahi");
    BOOST_TEST_EQ(q.handler().events.size(), std::size(want) + 1);
    BOOST_TEST_EQ(q.handler().t.str(), "");
}

void pausing() {
    // paused() suspends the write after each event; the next call resumes.
    auto const in = hex("5b 4e 55 01 53 55 02 68 69 5d");
    ub::basic_parser<raw> p(ub::parse_options{});
    p.handler().pause_every = 1;
    code ec;
    std::size_t at = 0;
    std::vector<std::size_t> steps;
    while (!p.done() && !ec && steps.size() < 16) {
        auto const n = p.write_some(false, ub::byte_view(in).subspan(at), ec);
        steps.push_back(n);
        at += n;
    }
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(at, in.size());
    // [, N, U1, S"hi", ]: one event per call, each returning its bytes.
    BOOST_TEST((steps == std::vector<std::size_t>{1, 1, 2, 5, 1}));
    BOOST_TEST_EQ(p.handler().events.size(), 5u);
    // Pausing every second event splits the same input into three calls.
    ub::basic_parser<raw> q(ub::parse_options{});
    q.handler().pause_every = 2;
    at = 0;
    std::size_t calls = 0;
    while (!q.done() && !ec && calls < 16) {
        at += q.write_some(false, ub::byte_view(in).subspan(at), ec);
        ++calls;
    }
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(calls, 3u);
    BOOST_TEST_EQ(at, in.size());
}

void suffix_and_reset() {
    auto const in = hex("5a 4e 55 07 41");
    parser p(ub::parse_options{});
    code ec;
    BOOST_TEST_EQ(p.write_some(true, in, ec), 1u);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(p.handler().ends, 1u);
    // After completion nothing more is consumed, and nothing fails.
    BOOST_TEST_EQ(p.write_some(true, ub::byte_view(in).subspan(1), ec), 0u);
    BOOST_TEST(!ec);
    // A reset reads the next root; leading no-op bytes are consumed.
    p.reset();
    p.handler().t.clear();
    BOOST_TEST_EQ(p.write_some(true, ub::byte_view(in).subspan(1), ec), 3u);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(p.handler().t.str(), "U7");
    BOOST_TEST_EQ(p.handler().noops, 1u);
    BOOST_TEST_EQ(p.offset(), 3u);
}

void sticky_errors() {
    auto const in = hex("5b 41 5d");
    parser p(ub::parse_options{});
    code ec;
    BOOST_TEST_EQ(p.write_some(false, in, ec), 1u);
    BOOST_TEST(ec == ub::errc::invalid_marker);
    BOOST_TEST_EQ(p.error_offset(), 1u);
    BOOST_TEST(p.last_error() == ub::errc::invalid_marker);
    // Every later write reports the same error and consumes nothing.
    for (int i = 0; i < 3; ++i) {
        code again;
        BOOST_TEST_EQ(p.write_some(false, hex("5a"), again), 0u);
        BOOST_TEST(again == ub::errc::invalid_marker);
    }
    p.reset();
    BOOST_TEST_EQ(p.write_some(false, hex("5a"), ec), 1u);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
}

void explicit_fail() {
    parser p(ub::parse_options{});
    code ec;
    p.write_some(true, hex("5b 55"), ec);
    BOOST_TEST(!ec);
    p.fail(ub::errc::invalid_state);
    BOOST_TEST_EQ(p.write_some(true, hex("01 5d"), ec), 0u);
    BOOST_TEST(ec == ub::errc::invalid_state);
    BOOST_TEST(!p.done());
    p.fail({});
    BOOST_TEST(p.last_error() == ub::errc::handler_error);
    std::error_code std_ec;
    p.reset();
    BOOST_TEST_EQ(p.write_some(false, "Z", 1, std_ec), 1u);
    BOOST_TEST(!std_ec);
}

/** Refuses the n-th value callback, with or without its own code. */
struct refusing : recorder {
    int left;
    bool with_code;

    refusing(int n, bool c) : left(n), with_code(c) {}

    bool count(code& ec) {
        if ((--left) != 0) {
            return true;
        }
        if (with_code) {
            ec = std::make_error_code(std::errc::operation_canceled);
        }
        return false;
    }

    // The parser calls the handler's own callback: this one replaces the recorder's.
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method)
    bool on_integer(std::int64_t v, ub::marker m, code& ec) {
        return recorder::on_integer(v, m, ec) && count(ec);
    }
};

void handler_failure() {
    auto const in = hex("5b 55 01 55 02 55 03 5d");
    for (bool const with_code : {false, true}) {
        ub::basic_parser<refusing> p(ub::parse_options{}, 2, with_code);
        code ec;
        auto const n = p.write_some(false, in, ec);
        // The bytes of the refused event count as consumed.
        BOOST_TEST_EQ(n, 5u);
        if (with_code) {
            BOOST_TEST(ec == std::errc::operation_canceled);
        } else {
            BOOST_TEST(ec == ub::errc::handler_error);
        }
        BOOST_TEST_EQ(p.error_offset(), 3u);
        BOOST_TEST(!p.done());
        BOOST_TEST_EQ(p.write_some(false, in, ec), 0u);
    }
}

void workspace() {
    std::array<ub::parser_frame, 2> frames{};
    ub::basic_parser<recorder> p(ub::parser_workspace{frames}, ub::parse_options{});
    code ec;
    p.write_some(false, hex("5b 5b 5d 5d"), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    p.reset();
    p.write_some(false, hex("5b 5b 5b 5d 5d 5d"), ec);
    BOOST_TEST(ec == ub::errc::workspace_exhausted);
    BOOST_TEST_EQ(p.error_offset(), 2u);
}

void limits() {
    ub::parse_options o;
    o.limits.max_document_size = 4;
    parser p(o);
    code ec;
    // The budget counts no-op bytes before the root, across writes.
    BOOST_TEST_EQ(p.write_some(true, hex("4e 4e 5b"), ec), 3u);
    p.write_some(true, hex("5a 5a"), ec);
    BOOST_TEST(ec == ub::errc::document_limit_exceeded);
    BOOST_TEST_EQ(p.error_offset(), 4u);
    // Huge counts are refused when the header is read, before any element.
    ub::parse_options few;
    few.limits.max_values = 10;
    parser q(few);
    q.write_some(true, hex("5b 24 5a 23 55 0a"), ec);
    BOOST_TEST(ec == ub::errc::value_limit_exceeded);
    BOOST_TEST_EQ(q.error_offset(), 4u);
    ub::parse_options narrow;
    narrow.limits.max_container_elements = 2;
    parser r(narrow);
    r.write_some(true, hex("5b 5a 5a 5a"), ec);
    BOOST_TEST(ec == ub::errc::element_limit_exceeded);
    BOOST_TEST_EQ(r.error_offset(), 3u);
    ub::parse_options short_text;
    short_text.limits.max_string_size = 2;
    short_text.limits.max_number_size = 1;
    parser s(short_text);
    s.write_some(true, hex("53 55 03"), ec);
    BOOST_TEST(ec == ub::errc::size_limit_exceeded);
    BOOST_TEST_EQ(s.error_offset(), 1u);
    parser t(short_text);
    t.write_some(true, hex("7b 55 03"), ec);
    BOOST_TEST(ec == ub::errc::size_limit_exceeded);
    parser u(short_text);
    u.write_some(true, hex("48 55 02"), ec);
    BOOST_TEST(ec == ub::errc::size_limit_exceeded);
}

#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
void throwing() {
    parser p(ub::parse_options{});
    BOOST_TEST_EQ(p.write_some(false, hex("5a")), 1u);
    parser q(ub::parse_options{});
    BOOST_TEST_THROWS(q.write_some(false, hex("41")), boost::system::system_error);
}
#endif

}  // namespace

int main() {
    fixtures();
    mixed_widths();
    short_strings();
    interrupted_utf8();
    fragments();
    raw_events();
    pausing();
    suffix_and_reset();
    sticky_errors();
    explicit_fail();
    handler_failure();
    workspace();
    limits();
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    throwing();
#endif
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
