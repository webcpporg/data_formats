// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull cursor steps the stable reader one event at a time. It must
// deliver exactly the events and diagnostics of read_all(), agree with the
// structural parser at every split of the input and with the index, and
// never duplicate, lose or reorder an event when stepping, skipping,
// stopping or resuming.

#include <webcpp/data_formats/bencode/basic_parser.hpp>
#include <webcpp/data_formats/bencode/cursor.hpp>
#include <webcpp/data_formats/bencode/validate.hpp>
#include <webcpp/data_formats/bencode/views.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
namespace be = webcpp::data_formats::bencode;
using code = boost::system::error_code;
using namespace std::string_view_literals;

static_assert(!std::copy_constructible<be::cursor>);
static_assert(!std::move_constructible<be::cursor>);
static_assert(std::constructible_from<be::cursor, be::byte_view>);
static_assert(std::constructible_from<be::cursor, std::vector<std::byte> const&>);
static_assert(!std::constructible_from<be::cursor, std::vector<std::byte>>);
static_assert(!std::constructible_from<be::cursor, std::string_view>);
static_assert(
    std::same_as<decltype(std::declval<be::cursor const&>().current()), be::event const&>);

/** One native event with its borrowed payload address. */
struct seen {
    be::event_kind type{};
    std::byte const* data{};
    std::size_t size{}, begin{}, end{}, payload{}, count{};
    bool nonminimal{};
    bool operator==(seen const&) const = default;
};

seen record(be::event const& e) {
    return {
        .type = e.type,
        .data = e.data.empty() ? nullptr : e.data.data(),
        .size = e.data.size(),
        .begin = e.begin,
        .end = e.end,
        .payload = e.payload,
        .count = e.count,
        .nonminimal = e.nonminimal,
    };
}

/** The events and the outcome of read_all(). */
struct trace {
    std::vector<seen> events;
    std::optional<be::diagnostic> failure;
};

trace by_reader(be::byte_view input, be::parse_options const& opts = {}) {
    trace t;
    auto keep = [&](be::event const& e) -> be::result<be::flow> {
        t.events.push_back(record(e));
        return be::flow::next;
    };
    auto const r = be::read_all(keep, input, opts);
    if (!r) {
        t.failure = r.error();
    }
    return t;
}

trace by_cursor(be::byte_view input, be::parse_options const& opts = {}) {
    trace t;
    code ec;
    be::cursor c(input, opts, be::cursor_mode::single, ec);
    while (!c.done()) {
        t.events.push_back(record(c.current()));
        c.next(ec);
    }
    BOOST_TEST(ec == c.last_error());
    t.failure = c.failure();
    return t;
}

bool same(std::optional<be::diagnostic> const& a, std::optional<be::diagnostic> const& b) {
    if (a.has_value() != b.has_value()) {
        return false;
    }
    return !a || (a->code == b->code && a->offset == b->offset && a->where == b->where &&
                  a->consumed == b->consumed);
}

void agree_with_reader(be::byte_view input, be::parse_options const& opts = {}) {
    auto const expected = by_reader(input, opts);
    auto const actual = by_cursor(input, opts);
    BOOST_TEST(actual.events == expected.events);
    BOOST_TEST(same(actual.failure, expected.failure));
}

/** A normalized token stream: the logical content of the events. */
using tokens = std::vector<std::string>;

tokens cursor_tokens(be::byte_view input, code& ec) {
    tokens out;
    std::string scalar;
    be::cursor c(input, be::parse_options(), be::cursor_mode::single, ec);
    for (; !c.done(); c.next(ec)) {
        auto const& e = c.current();
        using enum be::event_kind;
        switch (e.type) {
            case dictionary_begin: out.emplace_back("d"); break;
            case array_begin: out.emplace_back("l"); break;
            case array_end:
            case dictionary_end: out.emplace_back("e"); break;
            case key: out.push_back("k:" + std::string(be::as_text(e.data))); break;
            case integer_begin:
            case bytes_begin: scalar.clear(); break;
            case integer_part:
            case bytes_part: scalar.append(be::as_text(e.data)); break;
            case integer_end: out.push_back("i:" + scalar); break;
            case bytes_end: out.push_back("s:" + scalar); break;
            case document_begin:
            case document_end: break;
        }
    }
    return out;
}

/** Rebuild the same tokens from the named callbacks of the structural parser. */
struct normalizer {
    static constexpr auto max_array_size = std::numeric_limits<std::size_t>::max();
    static constexpr auto max_dictionary_size = max_array_size;
    static constexpr auto max_key_size = max_array_size;
    static constexpr auto max_bytes_size = max_array_size;
    static constexpr auto max_integer_digits = max_array_size;

    tokens out;
    std::string scalar;

    bool on_document_begin(code& /*unused*/) {
        out.clear();
        scalar.clear();
        return true;
    }

    static bool on_document_end(code& /*unused*/) { return true; }

    bool on_array_begin(code& /*unused*/) {
        out.emplace_back("l");
        return true;
    }

    bool on_array_end(std::size_t /*unused*/, code& /*unused*/) {
        out.emplace_back("e");
        return true;
    }

    bool on_dictionary_begin(code& /*unused*/) {
        out.emplace_back("d");
        return true;
    }

    bool on_dictionary_end(std::size_t /*unused*/, code& /*unused*/) {
        out.emplace_back("e");
        return true;
    }

    bool part(be::byte_view b) {
        scalar.append(be::as_text(b));
        return true;
    }

    bool finish(std::string_view prefix, std::string_view last) {
        scalar.append(last);
        out.push_back(std::string(prefix) + scalar);
        scalar.clear();
        return true;
    }

    bool on_key_part(be::byte_view b, std::size_t /*unused*/, code& /*unused*/) { return part(b); }

    bool on_key(be::byte_view b, std::size_t /*unused*/, code& /*unused*/) {
        return finish("k:", be::as_text(b));
    }

    bool on_bytes_part(be::byte_view b, std::size_t /*unused*/, code& /*unused*/) {
        return part(b);
    }

    bool on_bytes(be::byte_view b, std::size_t /*unused*/, code& /*unused*/) {
        return finish("s:", be::as_text(b));
    }

    bool on_integer_part(std::string_view p, std::size_t /*unused*/, code& /*unused*/) {
        scalar.append(p);
        return true;
    }

    bool on_int64(std::int64_t /*unused*/, std::string_view last, std::size_t /*unused*/,
                  code& /*unused*/) {
        return finish("i:", last);
    }

    bool on_uint64(std::uint64_t /*unused*/, std::string_view last, std::size_t /*unused*/,
                   code& /*unused*/) {
        return finish("i:", last);
    }

    bool on_big_integer(std::string_view last, std::size_t /*unused*/, code& /*unused*/) {
        return finish("i:", last);
    }
};

// Recurses once per nesting level of a fixture, a few levels at most.
// NOLINTNEXTLINE(misc-no-recursion)
void view_tokens(be::views::value_view v, tokens& out) {
    switch (v.kind()) {
        case be::kind::integer: out.push_back("i:" + std::string(v.get_integer())); return;
        case be::kind::byte_string:
            out.push_back("s:" + std::string(be::as_text(v.payload_bytes())));
            return;
        case be::kind::array:
            out.emplace_back("l");
            for (auto const item : *v.try_as_array()) {
                view_tokens(item, out);
            }
            out.emplace_back("e");
            return;
        case be::kind::object:
            out.emplace_back("d");
            for (auto [key, value] : *v.try_as_object()) {
                out.push_back("k:" + std::string(be::as_text(key)));
                view_tokens(value, out);
            }
            out.emplace_back("e");
            return;
    }
}

// Small canonical fixtures, including binary keys, empty strings and big integers.
constexpr std::array fixtures{
    "0:"sv,
    "i-12e"sv,
    "d0:0:e"sv,
    "ld1:klee0:e"sv,
    "d2:ab2:\0\xff"
    "e"sv,
    "li0ei-1ee"sv,
    "10:0123456789"sv,
    "d4:infod1:ali0ei-12e3:abceee"sv,
    "i18446744073709551616e"sv,
    "d1:ad0:0:e1:b0:e"sv,
};

void parser_and_views_agree() {
    for (auto const fixture : fixtures) {
        auto const input = be::as_bytes(fixture);
        code ec;
        auto const expected = cursor_tokens(input, ec);
        BOOST_TEST(!ec);
        auto doc = be::views::parse_view(input);
        if (!BOOST_TEST(doc.has_value())) {
            continue;
        }
        tokens indexed;
        view_tokens(doc->root(), indexed);
        BOOST_TEST(indexed == expected);
        // Every two-way split of the same bytes through the structural parser.
        be::basic_parser<normalizer> p({});
        for (std::size_t cut = 0; cut <= fixture.size(); ++cut) {
            p.reset();
            std::string first(fixture.substr(0, cut));
            std::string rest(fixture.substr(cut));
            auto n = p.write_some(true, first.data(), first.size(), ec);
            first.assign(first.size(), '!');
            n += p.write_some(false, rest.data(), rest.size(), ec);
            BOOST_TEST(!ec && n == fixture.size() && p.done());
            BOOST_TEST(p.handler().out == expected);
        }
        // One byte per write.
        p.reset();
        for (std::size_t i = 0; i < fixture.size(); ++i) {
            char const c = fixture[i];
            BOOST_TEST(p.write_some(i + 1 != fixture.size(), &c, 1, ec) == 1 && !ec);
        }
        BOOST_TEST(p.done() && p.handler().out == expected);
    }
}

void priming_and_stepping() {
    auto const input = be::as_bytes("d1:ai1ee");
    be::cursor c(input);
    BOOST_TEST(!c.done() && !c.last_error() && !c.failure());
    BOOST_TEST(c.current().type == be::event_kind::document_begin);
    BOOST_TEST(c.input().data() == input.data() && c.input().size() == input.size());
    using enum be::event_kind;
    std::vector<be::event_kind> kinds;
    std::vector<std::size_t> depths;
    std::vector<std::optional<be::kind>> parents;
    code ec;
    for (; !c.done(); c.next(ec)) {
        kinds.push_back(c.current().type);
        depths.push_back(c.depth());
        parents.push_back(c.parent());
        BOOST_TEST(c.consumed() == c.current().end);
    }
    BOOST_TEST(!ec && c.consumed() == input.size());
    BOOST_TEST(kinds == (std::vector{document_begin, dictionary_begin, key, integer_begin,
                                     integer_part, integer_end, dictionary_end, document_end}));
    BOOST_TEST(depths == (std::vector<std::size_t>{0, 0, 1, 1, 1, 1, 0, 0}));
    auto const object = std::optional<be::kind>(be::kind::object);
    BOOST_TEST(parents == (std::vector<std::optional<be::kind>>{
                              {}, {}, object, object, object, object, {}, {}}));
    // Normal exhaustion is sticky and clear.
    c.next(ec);
    BOOST_TEST(c.done() && !ec);
    c.skip(ec);
    BOOST_TEST(c.done() && !ec);
    // Payload spans borrow the input itself and outlive the event.
    be::cursor again(input);
    while (!again.done() && again.current().type != key) {
        again.next(ec);
    }
    auto const name = again.current().data;
    again.next(ec);
    BOOST_TEST(name.data() == input.data() + 3 && be::as_text(name) == "a");
}

void same_as_reader() {
    for (auto const fixture : fixtures) {
        agree_with_reader(be::as_bytes(fixture));
    }
    // Malformed input, budgets, policy and framing keep read_all's diagnostics.
    for (auto const bad : {
             ""sv,
             "i-0e"sv,
             "i01e"sv,
             "i-e"sv,
             "d1:ae"sv,
             "di0ee"sv,
             "1x"sv,
             "01:x"sv,
             "3:a"sv,
             "l"sv,
             "leX"sv,
             "d1:b0:1:a0:e"sv,
             "d0:0:0:0:e"sv,
             "x"sv,
             "e"sv,
         }) {
        agree_with_reader(be::as_bytes(bad));
    }
    agree_with_reader(be::as_bytes("lleee"), {.limits = {.max_depth = 1}});
    agree_with_reader(be::as_bytes("d1:k0:e"), {.limits = {.max_tokens = 2}});
    agree_with_reader(be::as_bytes("l0:0:e"), {.limits = {.max_array_elements = 1}});
    agree_with_reader(be::as_bytes("i12e"), {.limits = {.max_document_size = 3}});
    agree_with_reader(be::as_bytes("6:abcdef"), {.limits = {.max_document_size = 4}});
    agree_with_reader(be::as_bytes("i-12e"), {.limits = {.max_integer_digits = 1}});
    be::parse_options inspect;
    inspect.policy = be::parsing_mode::inspect;
    agree_with_reader(be::as_bytes("d00:00:e"), inspect);
    agree_with_reader(be::as_bytes("d00:00:e"));
    be::parse_options prefix;
    prefix.mode = be::framing::prefix;
    agree_with_reader(be::as_bytes("leX"), prefix);
}

void every_mutation() {
    // The fuzz smoke seeds: every prefix and every single-byte replacement.
    for (std::string wire : {
             "d4:infod1:ali0ei-12e3:abceee",
             "0:",
             "le",
             "de",
             "i18446744073709551616e",
             "d0:0:1:xlee",
         }) {
        auto const check = [](std::string_view bytes) {
            auto const input = be::as_bytes(bytes);
            auto const expected = by_reader(input);
            auto const actual = by_cursor(input);
            if (!BOOST_TEST(actual.events == expected.events) ||
                !BOOST_TEST(same(actual.failure, expected.failure))) {
                return false;
            }
            auto const doc = be::views::parse_view(input);
            if (!BOOST_TEST(doc.has_value() == !actual.failure)) {
                return false;
            }
            if (!doc) {
                return BOOST_TEST(doc.error().code == actual.failure->code);
            }
            return true;
        };
        for (std::size_t n = 0; n <= wire.size(); ++n) {
            if (!check(std::string_view(wire).substr(0, n))) {
                return;
            }
        }
        for (char& ch : wire) {
            auto const old = ch;
            for (int value = 0; value != 256; ++value) {
                ch = static_cast<char>(value);
                if (!check(wire)) {
                    return;
                }
            }
            ch = old;
        }
    }
}

void sticky_failure() {
    auto const input = be::as_bytes("d1:ai1e1:ai2ee");
    code ec;
    be::cursor c(input, be::parse_options(), be::cursor_mode::single, ec);
    BOOST_TEST(!ec);
    std::size_t delivered = 0;
    while (!c.done()) {
        ++delivered;
        c.next(ec);
    }
    BOOST_TEST(ec == be::errc::duplicate_dictionary_key && c.last_error() == ec);
    BOOST_TEST(c.failure() && c.failure()->offset.value == 7);
    BOOST_TEST(delivered == 6);
    for (int i = 0; i != 3; ++i) {
        ec.clear();
        c.next(ec);
        BOOST_TEST(ec == be::errc::duplicate_dictionary_key && c.done());
        ec.clear();
        c.skip(ec);
        BOOST_TEST(ec == be::errc::duplicate_dictionary_key && c.done());
    }
    BOOST_TEST(!c.parent() && c.consumed() == 10);
    // A truncated stable buffer is a failure, never an end.
    be::cursor cut(be::as_bytes("li1e3:ab"));
    while (!cut.done()) {
        cut.next(ec);
    }
    BOOST_TEST(ec == be::errc::incomplete_string && cut.failure()->offset.value == 8);
    be::cursor open(be::as_bytes("li1e"));
    while (!open.done()) {
        open.next(ec);
    }
    BOOST_TEST(ec == be::errc::incomplete_document);
    // A priming failure is reported by the constructor and stored.
    be::cursor empty(be::as_bytes(""), be::parse_options(), be::cursor_mode::single, ec);
    BOOST_TEST(!ec && !empty.done() && empty.current().type == be::event_kind::document_begin);
    empty.next(ec);
    BOOST_TEST(ec == be::errc::incomplete_document && empty.done());
    be::cursor deep(be::as_bytes("ll"), {.limits = {.max_depth = 0}}, be::cursor_mode::single, ec);
    BOOST_TEST(!ec);
    deep.next(ec);
    BOOST_TEST(ec == be::errc::depth_limit_exceeded);
}

void framing() {
    code ec;
    // Single mode with document framing rejects a second root after document_end.
    be::cursor single(be::as_bytes("i1ei2e"));
    std::vector<be::event_kind> kinds;
    while (!single.done()) {
        kinds.push_back(single.current().type);
        single.next(ec);
    }
    BOOST_TEST(kinds.back() == be::event_kind::document_end);
    BOOST_TEST(ec == be::errc::trailing_data && single.failure()->offset.value == 3);
    // Prefix framing stops after the root and leaves the suffix unread.
    be::parse_options prefix;
    prefix.mode = be::framing::prefix;
    be::cursor head(be::as_bytes("leXYZ"), prefix);
    while (!head.done()) {
        head.next(ec);
    }
    BOOST_TEST(!ec && head.consumed() == 2);
    // A sequence reads every root with absolute offsets.
    auto const many = be::as_bytes("i1e0:d1:ai2ee");
    be::cursor seq(many, be::parse_options(), be::cursor_mode::sequence);
    std::vector<std::size_t> roots;
    std::vector<std::size_t> ends;
    std::size_t keys = 0;
    while (!seq.done()) {
        auto const& e = seq.current();
        if (e.type == be::event_kind::document_begin) {
            roots.push_back(e.begin);
        }
        if (e.type == be::event_kind::document_end) {
            ends.push_back(e.end);
        }
        if (e.type == be::event_kind::key) {
            ++keys;
            BOOST_TEST(e.begin == 6 && e.payload == 8 && be::as_text(e.data) == "a");
            BOOST_TEST(e.data.data() == many.data() + 8);
        }
        seq.next(ec);
    }
    BOOST_TEST(!ec && keys == 1 && seq.consumed() == many.size());
    BOOST_TEST(roots == (std::vector<std::size_t>{0, 3, 5}));
    BOOST_TEST(ends == (std::vector<std::size_t>{3, 5, 13}));
    // An empty sequence has no events; a truncated last root fails with an absolute offset.
    be::cursor const none(be::as_bytes(""), be::parse_options(), be::cursor_mode::sequence, ec);
    BOOST_TEST(!ec && none.done());
    be::cursor partial(be::as_bytes("i1ei2"), be::parse_options(), be::cursor_mode::sequence);
    while (!partial.done()) {
        partial.next(ec);
    }
    BOOST_TEST(ec == be::errc::incomplete_document && partial.failure()->offset.value == 5);
    // Budgets apply to each root of a sequence.
    be::cursor budget(be::as_bytes("i1ei2ei3e"), {.limits = {.max_document_size = 3}},
                      be::cursor_mode::sequence);
    std::size_t documents = 0;
    while (!budget.done()) {
        if (budget.current().type == be::event_kind::document_end) {
            ++documents;
        }
        budget.next(ec);
    }
    BOOST_TEST(!ec && documents == 3);
}

std::vector<seen> all_events(be::byte_view input) {
    std::vector<seen> out;
    code ec;
    be::cursor c(input);
    for (; !c.done(); c.next(ec)) {
        out.push_back(record(c.current()));
    }
    BOOST_TEST(!ec);
    return out;
}

/** Stop after k events, then resume: nothing is lost or repeated. */
void resume_after(be::byte_view input, std::vector<seen> const& events, std::size_t k) {
    be::cursor c(input);
    code ec;
    std::vector<seen> first;
    std::vector<seen> second;
    for (std::size_t i = 0; i < k && !c.done(); ++i, c.next(ec)) {
        first.push_back(record(c.current()));
    }
    for (; !c.done(); c.next(ec)) {
        second.push_back(record(c.current()));
    }
    first.insert(first.end(), second.begin(), second.end());
    BOOST_TEST(!ec && first == events);
}

/** The index of the event that ends the value whose first event is at k. */
std::size_t value_end(std::vector<seen> const& events, std::size_t k) {
    auto const opening = [](be::event_kind t) {
        using enum be::event_kind;
        return t == document_begin || t == integer_begin || t == bytes_begin || t == array_begin ||
               t == dictionary_begin;
    };
    auto const closing = [](be::event_kind t) {
        using enum be::event_kind;
        return t == document_end || t == integer_end || t == bytes_end || t == array_end ||
               t == dictionary_end;
    };
    if (!opening(events[k].type)) {
        return k;
    }
    std::size_t nested = 0;
    std::size_t match = k;
    for (; match < events.size(); ++match) {
        if (opening(events[match].type)) {
            ++nested;
        } else if (closing(events[match].type)) {
            --nested;
        }
        if (nested == 0) {
            break;
        }
    }
    return match;
}

/** Skip at event k removes exactly the value that starts there. */
void skip_at(be::byte_view input, std::vector<seen> const& events, std::size_t k) {
    be::cursor c(input);
    code ec;
    for (std::size_t i = 0; i < k; ++i) {
        c.next(ec);
    }
    auto const match = value_end(events, k);
    c.skip(ec);
    std::vector<seen> rest;
    for (; !c.done(); c.next(ec)) {
        rest.push_back(record(c.current()));
    }
    std::vector<seen> const expected(events.begin() + static_cast<std::ptrdiff_t>(match) + 1,
                                     events.end());
    BOOST_TEST(!ec && rest == expected);
}

void skipping_and_resuming() {
    for (auto const fixture : fixtures) {
        auto const input = be::as_bytes(fixture);
        auto const events = all_events(input);
        for (std::size_t k = 0; k <= events.size(); ++k) {
            resume_after(input, events, k);
        }
        for (std::size_t k = 0; k < events.size(); ++k) {
            skip_at(input, events, k);
        }
    }
    // Skipping a malformed subtree reports its failure.
    be::cursor bad(be::as_bytes("ld1:b0:1:a0:ee"));
    code ec;
    bad.next(ec);
    bad.next(ec);
    BOOST_TEST(bad.current().type == be::event_kind::dictionary_begin);
    bad.skip(ec);
    BOOST_TEST(ec == be::errc::unordered_dictionary_keys && bad.done());
}

void storage() {
    code ec;
    std::array<be::parser_frame, 1> frames{};
    be::basic_cursor<0> borrowed(be::parser_workspace{frames}, be::as_bytes("li1ee"),
                                 be::parse_options(), be::cursor_mode::single, ec);
    BOOST_TEST(!ec);
    while (!borrowed.done()) {
        borrowed.next(ec);
    }
    BOOST_TEST(!ec);
    be::basic_cursor<0> shallow(be::parser_workspace{frames}, be::as_bytes("llee"));
    while (!shallow.done()) {
        shallow.next(ec);
    }
    BOOST_TEST(ec == be::errc::workspace_exhausted);
    be::basic_cursor<0> none(be::as_bytes("le"));
    none.next(ec);
    BOOST_TEST(ec == be::errc::workspace_exhausted);
    be::basic_cursor<2> inline_frames(be::as_bytes("lllee"));
    while (!inline_frames.done()) {
        inline_frames.next(ec);
    }
    BOOST_TEST(ec == be::errc::workspace_exhausted);
    be::basic_cursor<0> scalar(be::as_bytes("4:spam"));
    while (!scalar.done()) {
        scalar.next(ec);
    }
    BOOST_TEST(!ec);
}
}  // namespace

int main() {
    priming_and_stepping();
    same_as_reader();
    parser_and_views_agree();
    every_mutation();
    sticky_failure();
    framing();
    skipping_and_resuming();
    storage();
    return boost::report_errors();
}
