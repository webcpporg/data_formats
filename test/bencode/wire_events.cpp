// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Native events as generic Wire events, the event writer behind
// wire::forward, and lossless forwarding that stops and resumes anywhere.

#include <webcpp/data_formats/bencode/adapters/wire.hpp>
#include <webcpp/data_formats/bencode/sink.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace be = webcpp::data_formats::bencode;
namespace wire = webcpp::wire;
using code = boost::system::error_code;
using namespace std::literals;

static_assert(wire::event_cursor<be::adapters::wire_cursor<64>>);
static_assert(wire::event_cursor<be::adapters::wire_cursor<0>>);

constexpr auto u64max = std::numeric_limits<std::uint64_t>::max();
constexpr auto i64max = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

/** Render the observable fields of a generic event. */
std::string show(wire::event const& e) {
    static constexpr std::array kinds{
        "[",   "]",     "{",    "}",     "null", "undefined", "bool",   "int",
        "dec", "float", "text", "bytes", "tag",  "ext",       "native",
    };
    static constexpr std::array places{"root", "element", "key", "value"};
    std::string s = kinds[static_cast<std::size_t>(e.kind)];
    s += ' ';
    s += places[static_cast<std::size_t>(e.where)];
    s += '@' + std::to_string(e.depth) + ' ';
    if (e.kind == wire::event_kind::integer) {
        s += (e.negative ? "-" : "+") + std::to_string(e.argument);
    }
    s += be::as_text(e.data);
    if (e.count) {
        s += '#' + std::to_string(*e.count);
    }
    if (e.partial) {
        s += '~';
    }
    return s;
}

std::vector<std::string> generic(std::string_view bytes,
                                 be::cursor_mode mode = be::cursor_mode::single,
                                 be::parse_options const& opts = {}) {
    std::vector<std::string> out;
    be::cursor native(be::as_bytes(bytes), opts, mode);
    code ec;
    be::adapters::wire_cursor events(native, ec);
    for (; !events.done(); events.next(ec)) {
        out.push_back(show(events.current()));
    }
    BOOST_TEST(!ec);
    return out;
}

constexpr auto mixed =
    "d1:al0:i0ei-1ei9223372036854775807ei-9223372036854775808ei18446744073709551615e"
    "i18446744073709551616ei-18446744073709551616ei-18446744073709551617e3:a\0\xff"
    "e1:bd0:i7eee"sv;

void mapping() {
    auto const events = generic(mixed);
    std::vector<std::string> const expected{
        "{ root@0 ",
        "bytes key@1 a#1",
        "[ value@1 ",
        "bytes element@2 #0",
        "int element@2 +0",
        "int element@2 -0",
        "int element@2 +" + std::to_string(i64max),
        "int element@2 -" + std::to_string(i64max),
        "int element@2 +" + std::to_string(u64max),
        "dec element@2 18446744073709551616",
        "int element@2 -" + std::to_string(u64max),
        "dec element@2 -18446744073709551617",
        "bytes element@2 a\0\xff#3"s,
        "] value@1 ",
        "bytes key@1 b#1",
        "{ value@1 ",
        "bytes key@2 #0",
        "int value@2 +7",
        "} value@1 ",
        "} root@0 ",
    };
    BOOST_TEST(events == expected);

    // Offsets are the native ones, payloads borrow the input, nothing is partial.
    auto const input = be::as_bytes(mixed);
    be::cursor native(input);
    be::adapters::wire_cursor in(native);
    code ec;
    std::vector<std::uint64_t> offsets;
    for (; !in.done(); in.next(ec)) {
        auto const& e = in.current();
        offsets.push_back(e.offset);
        BOOST_TEST(!e.partial);
        if (e.kind == wire::event_kind::begin_array || e.kind == wire::event_kind::begin_map ||
            e.kind == wire::event_kind::end_array || e.kind == wire::event_kind::end_map) {
            BOOST_TEST(!e.count);
        }
        if (!e.data.empty()) {
            BOOST_TEST(e.data.data() >= input.data() &&
                       e.data.data() + e.data.size() <= input.data() + input.size());
        }
    }
    BOOST_TEST(!ec && offsets.size() == expected.size());
    BOOST_TEST(offsets[0] == 0 && offsets[1] == 1 && offsets[2] == 4 && offsets[3] == 5);
    // End events carry the offset of their opening marker, like the native events.
    BOOST_TEST(offsets[13] == 4 && offsets[15] == 156 && offsets[18] == 156 && offsets[19] == 0);

    // Scalar roots.
    BOOST_TEST(generic("i-42e") == std::vector<std::string>{"int root@0 -41"});
    BOOST_TEST(generic("3:abc") == std::vector<std::string>{"bytes root@0 abc#3"});
    BOOST_TEST(generic("0:") == std::vector<std::string>{"bytes root@0 #0"});
    // Each root of a sequence is a root value.
    BOOST_TEST(
        generic("i1e0:le", be::cursor_mode::sequence) ==
        (std::vector<std::string>{"int root@0 +1", "bytes root@0 #0", "[ root@0 ", "] root@0 "}));
    BOOST_TEST(generic("", be::cursor_mode::sequence).empty());
}

void key_printing() {
    // One generic algorithm over the Bencode cursor: print every key, with its depth.
    be::cursor native(be::as_bytes(mixed));
    code ec;
    be::adapters::wire_cursor in(native, ec);
    std::string printed;
    auto printer = [&](wire::event const& e, code&) {
        if (e.where == wire::position::key) {
            printed += std::to_string(e.depth) + ":" + std::string(be::as_text(e.data)) + ";";
        }
        return wire::flow::next;
    };
    BOOST_TEST(wire::drive(in, printer, ec) == wire::drive_status::completed);
    BOOST_TEST(!ec && printed == "1:a;1:b;2:;");
}

/** Forward generic events into a span encoder and return the written bytes. */
struct target {
    std::array<std::byte, 512> storage{};
    be::span_sink sink{storage};
    be::encoder<be::span_sink> encoder{sink};
    be::adapters::event_writer<be::span_sink> writer{encoder};

    [[nodiscard]] std::string bytes() const {
        return std::string(be::as_text(be::byte_view(storage).first(sink.bytes_written())));
    }
};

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
    mixed,
};

void lossless_forward() {
    for (auto const fixture : fixtures) {
        auto const total = generic(fixture).size();
        // Stop after k events, then resume: the copy is exact for every k.
        for (std::size_t k = 0; k <= total; ++k) {
            be::cursor native(be::as_bytes(fixture));
            code ec;
            be::adapters::wire_cursor in(native, ec);
            target out;
            std::size_t delivered = 0;
            auto stopping = [&](wire::event const& e, code& error) {
                auto const action = wire::forward(e, out.writer, error);
                return ++delivered == k ? wire::flow::stop : action;
            };
            auto const first = wire::drive(in, stopping, ec);
            BOOST_TEST(!ec);
            // The stop consumes event k, even the last one; k == 0 never stops.
            BOOST_TEST(first ==
                       (k == 0 ? wire::drive_status::completed : wire::drive_status::stopped));
            wire::encoder_visitor<decltype(out.writer)> rest{out.writer};
            BOOST_TEST(wire::drive(in, rest, ec) == wire::drive_status::completed && !ec);
            BOOST_TEST(out.encoder.finish().has_value() && out.encoder.done());
            BOOST_TEST(out.bytes() == fixture);
        }
    }
}

/** Pump with a stop after event k, then resume with a fresh pump. */
void stop_and_resume(std::string_view fixture, std::vector<std::string> const& events,
                     std::size_t k) {
    be::cursor native(be::as_bytes(fixture));
    code ec;
    be::adapters::wire_cursor in(native, ec);
    std::vector<std::string> seen;
    auto collect = [&](wire::event const& e, code&) {
        seen.push_back(show(e));
        return seen.size() == k ? wire::flow::stop : wire::flow::next;
    };
    while (wire::drive(in, collect, ec) == wire::drive_status::stopped) {
    }
    BOOST_TEST(!ec && seen == events);
}

/** Hand off to a new adapter over the same native cursor after k steps. */
void hand_off(std::string_view fixture, std::vector<std::string> const& events, std::size_t k) {
    code ec;
    be::cursor again(be::as_bytes(fixture));
    be::adapters::wire_cursor before(again, ec);
    for (std::size_t i = 0; i < k; ++i) {
        before.next(ec);
    }
    be::adapters::wire_cursor after(again, ec);
    std::vector<std::string> tail;
    for (; !after.done(); after.next(ec)) {
        tail.push_back(show(after.current()));
    }
    BOOST_TEST(!ec);
    BOOST_TEST(tail == std::vector<std::string>(events.begin() + static_cast<std::ptrdiff_t>(k),
                                                events.end()));
}

/** The index of the event that closes the container opened at event k. */
std::size_t container_end(std::vector<std::string> const& events, std::size_t k) {
    std::size_t nested = 0;
    std::size_t match = k;
    for (; match < events.size(); ++match) {
        auto const mark = events[match][0];
        if (mark == '[' || mark == '{') {
            ++nested;
        } else if (mark == ']' || mark == '}') {
            --nested;
        }
        if (nested == 0) {
            break;
        }
    }
    return match;
}

/** Skip the value that starts at event k. */
void skip_at(std::string_view fixture, std::vector<std::string> const& events, std::size_t k) {
    code ec;
    be::cursor third(be::as_bytes(fixture));
    be::adapters::wire_cursor skipping(third, ec);
    for (std::size_t i = 0; i < k; ++i) {
        skipping.next(ec);
    }
    auto const opened = skipping.current().kind;
    auto const match =
        opened == wire::event_kind::begin_array || opened == wire::event_kind::begin_map
            ? container_end(events, k)
            : k;
    skipping.skip(ec);
    std::vector<std::string> rest;
    for (; !skipping.done(); skipping.next(ec)) {
        rest.push_back(show(skipping.current()));
    }
    BOOST_TEST(!ec);
    BOOST_TEST(rest == std::vector<std::string>(
                           events.begin() + static_cast<std::ptrdiff_t>(match) + 1, events.end()));
}

void stop_skip_and_handoff() {
    for (auto const fixture : fixtures) {
        auto const events = generic(fixture);
        for (std::size_t k = 0; k <= events.size(); ++k) {
            stop_and_resume(fixture, events, k);
            if (k == events.size()) {
                continue;
            }
            hand_off(fixture, events, k);
            skip_at(fixture, events, k);
        }
    }
    // Start inside a document: the adapter resumes at the native position.
    be::cursor native(be::as_bytes(mixed));
    code ec;
    for (int i = 0; i != 3; ++i) {
        native.next(ec);  // document_begin, dictionary_begin, key "a"
    }
    be::adapters::wire_cursor const inside(native, ec);
    BOOST_TEST(!ec && show(inside.current()) == "[ value@1 ");
}

void failures() {
    for (auto [bytes, why] : {
             std::pair{"d1:ai1e"sv, be::errc::incomplete_document},
             std::pair{"d1:b0:1:a0:e"sv, be::errc::unordered_dictionary_keys},
             std::pair{"l3:ab"sv, be::errc::incomplete_string},
             std::pair{"i1ei2e"sv, be::errc::trailing_data},
         }) {
        be::cursor native(be::as_bytes(bytes));
        code ec;
        be::adapters::wire_cursor in(native, ec);
        BOOST_TEST(!ec);
        while (!in.done()) {
            in.next(ec);
        }
        BOOST_TEST(ec == why && in.error() == why && native.last_error() == why);
        for (int i = 0; i != 2; ++i) {
            ec.clear();
            in.next(ec);
            BOOST_TEST(ec == why && in.done());
            ec.clear();
            in.skip(ec);
            BOOST_TEST(ec == why);
        }
    }
    // A priming failure reaches both constructors.
    be::cursor empty(be::as_bytes(""));
    code ec;
    be::adapters::wire_cursor const first(empty, ec);
    BOOST_TEST(ec == be::errc::incomplete_document && first.done());
    be::adapters::wire_cursor const second(empty);
    BOOST_TEST(second.done() && second.error() == be::errc::incomplete_document);
}

be::parse_options inspection() {
    be::parse_options opts;
    opts.policy = be::parsing_mode::inspect;
    return opts;
}

void canonical_lengths() {
    // The native cursor flags a redundant length zero under inspection. The
    // adapter refuses that string where a strict reader does, with the same
    // code and offset, and keeps the refusal as its own sticky failure.
    for (auto [bytes, at] : {
             std::pair{"03:abc"sv, 0u},
             std::pair{"05:ab"sv, 0u},
             std::pair{"d02:ab01:xe"sv, 1u},
             std::pair{"d1:a02:xye"sv, 4u},
             std::pair{"li1e000:e"sv, 4u},
             std::pair{"le03:abc"sv, 2u},
         }) {
        auto const sequence = bytes.starts_with("le");
        auto const mode = sequence ? be::cursor_mode::sequence : be::cursor_mode::single;
        be::cursor flagged(be::as_bytes(bytes), inspection(), mode);
        code ec;
        be::adapters::wire_cursor in(flagged, ec);
        std::size_t events = 0;
        while (!in.done()) {
            ++events;
            in.next(ec);
        }
        BOOST_TEST(ec == be::errc::non_canonical_encoding);
        BOOST_TEST(in.error() == be::errc::non_canonical_encoding);
        // The native cursor itself accepted the string.
        BOOST_TEST(!flagged.last_error() && !flagged.done());
        auto const own = in.failure();
        BOOST_TEST(own.has_value());
        if (own) {
            BOOST_TEST(own->offset.value == at && own->consumed == at);
        }
        for (int i = 0; i != 2; ++i) {
            ec.clear();
            in.next(ec);
            BOOST_TEST(ec == be::errc::non_canonical_encoding && in.done());
            ec.clear();
            in.skip(ec);
            BOOST_TEST(ec == be::errc::non_canonical_encoding);
        }
        // A strict cursor stops at the same string.
        be::cursor strict(be::as_bytes(bytes), be::parse_options(), mode);
        be::adapters::wire_cursor checked(strict, ec);
        std::size_t strict_events = 0;
        while (!checked.done()) {
            ++strict_events;
            checked.next(ec);
        }
        BOOST_TEST(ec == be::errc::non_canonical_encoding && strict_events == events);
        // That failure is the native one, passed through.
        auto const native = checked.failure();
        BOOST_TEST(native.has_value() && strict.failure().has_value());
        if (native && strict.failure()) {
            BOOST_TEST(native->offset.value == at && native->code == strict.failure()->code &&
                       native->consumed == strict.failure()->consumed);
        }

        // Forwarding stops before the refused string reaches the encoder.
        be::cursor copy(be::as_bytes(bytes), inspection(), mode);
        be::adapters::wire_cursor source(copy, ec);
        target out;
        wire::encoder_visitor<decltype(out.writer)> pump{out.writer};
        if (!ec) {
            BOOST_TEST(wire::drive(source, pump, ec) == wire::drive_status::failed);
        }
        BOOST_TEST(ec == be::errc::non_canonical_encoding);
        // The copy is the exact input before the refused string.
        auto const written = out.bytes();
        BOOST_TEST(written.size() <= at && written == bytes.substr(0, written.size()));
    }
    // A canonical input reads and forwards identically under inspection.
    BOOST_TEST(generic(mixed, be::cursor_mode::single, inspection()) == generic(mixed));
    for (auto const fixture : fixtures) {
        be::cursor native(be::as_bytes(fixture), inspection());
        code ec;
        be::adapters::wire_cursor in(native, ec);
        target out;
        wire::encoder_visitor<decltype(out.writer)> pump{out.writer};
        BOOST_TEST(wire::drive(in, pump, ec) == wire::drive_status::completed && !ec);
        BOOST_TEST(out.encoder.finish().has_value() && out.bytes() == fixture);
    }
}

void direct_steps() {
    // Stepping the native cursor while an adapter is in use is refused at
    // the adapter's next call, never resolved against a stale event.
    auto const bytes = "d1:ai1e1:bi2ee"sv;
    using step = void (*)(be::adapters::wire_cursor<64>&, code&);
    for (step call : {
             +[](be::adapters::wire_cursor<64>& in, code& ec) { in.skip(ec); },
             +[](be::adapters::wire_cursor<64>& in, code& ec) { in.next(ec); },
         }) {
        be::cursor native(be::as_bytes(bytes));
        code ec;
        be::adapters::wire_cursor in(native, ec);
        BOOST_TEST(!ec && show(in.current()) == "{ root@0 ");
        native.next(ec);  // key "a"
        call(in, ec);
        BOOST_TEST(ec == be::errc::invalid_state && in.done());
        BOOST_TEST(in.error() == be::errc::invalid_state && !native.last_error());
        auto const d = in.failure();
        BOOST_TEST(d.has_value());
        if (d) {
            BOOST_TEST(d->offset.value == native.consumed() && d->consumed == native.consumed());
        }
        ec.clear();
        in.next(ec);
        BOOST_TEST(ec == be::errc::invalid_state);
        // A new adapter takes over at the native current event.
        be::adapters::wire_cursor after(native, ec);
        std::vector<std::string> rest;
        for (; !after.done(); after.next(ec)) {
            rest.push_back(show(after.current()));
        }
        BOOST_TEST(!ec);
        BOOST_TEST(
            (rest == std::vector<std::string>{"bytes key@1 a#1", "int value@1 +1",
                                              "bytes key@1 b#1", "int value@1 +2", "} root@0 "}));
    }
    // A direct step to the end is refused too.
    be::cursor native(be::as_bytes(bytes));
    code ec;
    be::adapters::wire_cursor in(native, ec);
    native.skip(ec);
    native.next(ec);
    BOOST_TEST(native.done() && !native.last_error());
    in.next(ec);
    BOOST_TEST(ec == be::errc::invalid_state);
}

wire::event begin(wire::event_kind kind, std::optional<std::uint64_t> n = {}) {
    wire::event e{};
    e.kind = kind;
    e.count = n;
    return e;
}

void writer() {
    using enum wire::event_kind;
    auto const forward_all = [](std::vector<wire::event> const& events, target& out) {
        code ec;
        for (auto const& e : events) {
            wire::forward(e, out.writer, ec);
            if (ec) {
                break;
            }
        }
        return ec;
    };
    auto const negative = [](std::uint64_t argument) {
        wire::event e{};
        e.kind = integer;
        e.negative = true;
        e.argument = argument;
        return e;
    };
    wire::event big{};
    big.kind = decimal;
    big.data = be::as_bytes("-18446744073709551617"sv);
    {
        target out;
        // Counts are accepted and ignored; text is written as octets, keys included.
        auto const ec = forward_all(
            {
                begin(begin_array, 9),
                wire::make_integer(-5),
                wire::make_unsigned(u64max),
                negative(i64max),
                negative(i64max + 1),
                negative(u64max - 1),
                negative(u64max),
                big,
                begin(begin_map, 1),
                wire::make_text("k"),
                wire::make_text("v"),
                wire::make_bytes(be::as_bytes("l")),
                wire::make_bytes(be::as_bytes("\0"sv)),
                begin(end_map),
                begin(end_array),
            },
            out);
        BOOST_TEST(!ec);
        BOOST_TEST(out.bytes() ==
                   "li-5ei18446744073709551615ei-9223372036854775808ei-9223372036854775809e"
                   "i-18446744073709551615ei-18446744073709551616ei-18446744073709551617e"
                   "d1:k1:v1:l1:\0e"
                   "e"sv);
    }
    // What Bencode cannot represent is refused before the encoder sees it.
    wire::event flag{};
    flag.kind = boolean;
    wire::event real{};
    real.kind = floating;
    real.width = 64;
    wire::event tagged{};
    tagged.kind = tag;
    tagged.argument = 1;
    wire::event fragment = wire::make_bytes(be::as_bytes("ab"));
    fragment.partial = true;
    for (auto const kind : {null, undefined, extension, native}) {
        target out;
        code ec;
        wire::forward(begin(kind), out.writer, ec);
        BOOST_TEST(ec == wire::errc::unsupported_value && out.sink.bytes_written() == 0);
    }
    for (auto const& e : {flag, real, tagged, fragment}) {
        target out;
        code ec;
        wire::forward(begin(begin_array), out.writer, ec);
        wire::forward(e, out.writer, ec);
        BOOST_TEST(ec == wire::errc::unsupported_value && out.bytes() == "l");
        // The refusal never reached the encoder, which still accepts valid operations.
        ec.clear();
        wire::forward(begin(end_array), out.writer, ec);
        BOOST_TEST(!ec && out.bytes() == "le");
    }
    // The encoder's own checks report Bencode codes.
    wire::event spelled{};
    spelled.kind = decimal;
    spelled.data = be::as_bytes("007"sv);
    for (const auto& [events, why] : {
             std::pair{std::vector<wire::event>{spelled}, be::errc::invalid_integer},
             std::pair{std::vector<wire::event>{
                           begin(begin_map),
                           wire::make_text("b"),
                           wire::make_integer(1),
                           wire::make_text("a"),
                       },
                       be::errc::unordered_dictionary_keys},
             std::pair{std::vector<wire::event>{begin(begin_map), wire::make_integer(1)},
                       be::errc::invalid_dictionary_key},
             std::pair{std::vector<wire::event>{begin(end_map)}, be::errc::invalid_state},
             std::pair{std::vector<wire::event>{wire::make_integer(1), wire::make_integer(2)},
                       be::errc::trailing_data},
         }) {
        target out;
        BOOST_TEST(forward_all(events, out) == why);
    }
    // The encoder routes byte strings by position.
    target out;
    BOOST_TEST(!out.encoder.expects_key());
    BOOST_TEST(out.encoder.begin_object() && out.encoder.expects_key());
    BOOST_TEST(out.encoder.key("a") && !out.encoder.expects_key());
    BOOST_TEST(out.encoder.begin_array() && !out.encoder.expects_key());
    BOOST_TEST(out.encoder.end_array() && out.encoder.expects_key());
    BOOST_TEST(out.encoder.end_object() && !out.encoder.expects_key());
}
}  // namespace

int main() {
    mapping();
    key_printing();
    lossless_forward();
    stop_skip_and_handoff();
    failures();
    canonical_lengths();
    direct_steps();
    writer();
    return boost::report_errors();
}
