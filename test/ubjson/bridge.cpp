// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The generic event bridge: forwarding the events of a cursor, or of the
// push parser through adapters::wire_handler, into the encoder through
// adapters::event_writer reproduces a canonical input byte for byte;
// non-canonical encodings keep their values; lossy events are refused with
// unsupported_value and write nothing. Also the wire_handler's flow
// control: stop and resume, skip across writes, visitor failures.

#include <webcpp/data_formats/ubjson/codecs.hpp>
#include "../support/result.hpp"

#include "model.hpp"

#include <webcpp/wire/bridge.hpp>

#include <boost/config.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace test;
namespace wire = webcpp::wire;
using sink = ub::append_sink<std::string>;
using encoder = ub::encoder<sink>;
using writer = ub::adapters::event_writer<encoder>;

/** NaN and infinity are data here: the bridge keeps their bits. */
ub::encode_options lossless() {
    ub::encode_options o;
    o.non_finite = ub::non_finite::preserve;
    return o;
}

/** Forward every event of a cursor into a fresh encoder. */
std::string forward_cursor(ub::byte_view in, code& ec, ub::encode_options o = lossless()) {
    std::string out;
    encoder e{sink(out), o};
    writer w{e};
    wire::encoder_visitor<writer> v{w};
    ub::cursor c(in, ec);
    if (ec) {
        return {};
    }
    wire::drive(c, v, ec);
    if (!ec && !e.done()) {
        ec = ub::errc::incomplete;
    }
    return out;
}

/** Forward every event of the push parser, in one final write, into a fresh encoder. */
std::string forward_parser(ub::byte_view in, code& ec) {
    std::string out;
    encoder e{sink(out), lossless()};
    writer w{e};
    ub::basic_parser<ub::adapters::wire_handler<wire::encoder_visitor<writer>>> p(
        ub::parse_options{}, wire::encoder_visitor<writer>{w});
    p.write_some(false, in, ec);
    if (!ec && !e.done()) {
        ec = ub::errc::incomplete;
    }
    return out;
}

void canonical_inputs() {
    constexpr auto cases = std::to_array<char const*>({
        "5a",
        "54",
        "46",
        "55 00",
        "55 ff",
        "69 ff",
        "69 80",
        "49 01 00",
        "49 ff 7f",
        "6c 00 00 80 00",
        "6c 80 00 00 00",
        "4c 00 00 00 00 80 00 00 00",
        "4c 80 00 00 00 00 00 00 00",
        // H beyond the int64 range, both signs (generic integers), beyond
        // 64 bits (decimals), and a non-integral spelling (native H).
        "48 55 13 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 30 38",
        "48 55 14 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 35",
        "48 55 15 2d 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 36",
        "48 55 14 2d 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 30 39",
        "48 55 14 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 36",
        "48 55 15 2d 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 37",
        "48 55 06 31 2e 35 65 2d 33",
        "64 3f 80 00 00",
        "44 80 00 00 00 00 00 00 00",
        "64 7f a0 00 01",
        "53 55 00",
        "53 55 05 68 65 6c 6c 6f",
        // The subtype preserves optimized arrays and objects.
        "5b 24 55 23 55 02 01 02",
        "5b 24 49 23 55 02 00 01 00 02",
        "5b 24 5a 23 55 02",
        "5b 24 43 23 55 02 61 62",
        "5b 24 48 23 55 01 55 01 35",
        "7b 24 69 23 55 01 55 01 61 ff",
        "5b 5d",
        "7b 7d",
        "5b 23 55 00",
        "7b 23 55 00",
        "5b 55 01 5b 5a 5d 7b 55 00 54 7d 5d",
        "7b 23 55 02 55 01 61 5b 23 55 01 55 07 55 00 7b 55 01 62 46 7d",
    });
    for (auto const* c : cases) {
        auto const in = hex(c);
        code ec;
        auto const out = forward_cursor(in, ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(to_hex(ub::as_bytes(out)), to_hex(in));
        auto const again = forward_parser(in, ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(to_hex(ub::as_bytes(again)), to_hex(in));
    }
    // The encoder's default policy refuses a NaN: Draft 12 has no lossless rule for it.
    code refused;
    BOOST_TEST(forward_cursor(hex("64 7f a0 00 01"), refused, {}).empty());
    BOOST_TEST(refused == ub::errc::unsupported_value);
    // The serialized manifest is canonical: counted containers, minimal markers.
    model::manifest const m{
        .files = {{.name = "demo", .size = 42}, {.name = "", .size = 1ULL << 63U}},
        .tags = {{"k", "v"}},
    };
    code ec;
    auto const bytes_m = test_support::take(
        webcpp::codecs::encode(ub::format(), m, webcpp::codecs::tokens::return_string), ec);
    BOOST_TEST(forward_cursor(ub::as_bytes(bytes_m), ec) == bytes_m);
    BOOST_TEST(!ec);
    // Nested binary values retain their optimized byte array header.
    auto const binary = test_support::take(
        webcpp::codecs::encode(ub::format(), std::vector<std::vector<std::byte>>{{std::byte{1}}},
                               webcpp::codecs::tokens::return_string),
        ec);
    BOOST_TEST_EQ(to_hex(ub::as_bytes(binary)), "5b 23 55 01 5b 24 55 23 55 01 01");
    BOOST_TEST_EQ(to_hex(ub::as_bytes(forward_cursor(ub::as_bytes(binary), ec))),
                  to_hex(ub::as_bytes(binary)));
    BOOST_TEST(!ec);
}

void values_kept_encoding_changed() {
    struct row {
        char const* in;
        char const* out;
    };

    auto const rows = std::to_array<row>({
        // Non-minimal integers take the smallest marker.
        {.in = "4c 00 00 00 00 00 00 00 05", .out = "55 05"},
        {.in = "55 05", .out = "55 05"},
        // An integral H within the generic integer range is an integer event.
        {.in = "48 55 01 35", .out = "55 05"},
        {.in = "48 55 02 2d 30", .out = "55 00"},
        {.in = "48 55 03 2d 31 30", .out = "69 f6"},
        // C is text; no-op bytes are dropped.
        {.in = "43 61", .out = "53 55 01 61"},
        {.in = "4e 5b 4e 55 01 4e 5d 4e", .out = "5b 55 01 5d"},
        // Lengths take the smallest marker.
        {.in = "53 4c 00 00 00 00 00 00 00 01 41", .out = "53 55 01 41"},
    });
    for (auto const& r : rows) {
        code ec;
        auto const out = forward_cursor(hex(r.in), ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(to_hex(ub::as_bytes(out)), to_hex(hex(r.out)));
    }
}

wire::event begin(wire::event_kind k, std::optional<std::uint64_t> n = {}) {
    wire::event e{};
    e.kind = k;
    e.count = n;
    return e;
}

void lossy_forwards() {
    auto const attempt = [](std::vector<wire::event> const& events, code& ec) {
        ec.clear();
        std::string out;
        encoder e{sink(out)};
        writer w{e};
        wire::encoder_visitor<writer> v{w};
        for (auto const& ev : events) {
            v(ev, ec);
            if (ec) {
                break;
            }
        }
        return out;
    };
    using enum wire::event_kind;
    wire::event undefined_event{};
    undefined_event.kind = undefined;
    wire::event tag_event{};
    tag_event.kind = tag;
    tag_event.argument = 1;
    wire::event extension_event{};
    extension_event.kind = extension;
    extension_event.subtype = 1;
    wire::event half{};
    half.kind = floating;
    half.width = 16;
    half.argument = 0x3c00;
    auto fragment = wire::make_text("ab");
    fragment.partial = true;
    wire::event odd_native{};
    odd_native.kind = native;
    odd_native.subtype = 'x';
    for (auto const& lossy :
         {undefined_event, tag_event, extension_event, half, fragment, odd_native}) {
        code ec;
        auto const out = attempt({begin(begin_array), lossy}, ec);
        BOOST_TEST(ec == wire::errc::unsupported_value);
        BOOST_TEST_EQ(to_hex(ub::as_bytes(out)), "5b");
    }
    // UBJSON keys are text: an integer key from another format is refused.
    code ec;
    auto const out = attempt({begin(begin_map), wire::make_integer(1)}, ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    BOOST_TEST_EQ(to_hex(ub::as_bytes(out)), "7b");
    // Generic bytes are binary data; integers below -2^63 are exact H.
    wire::event low{};
    low.kind = integer;
    low.negative = true;
    low.argument = ~std::uint64_t{0};
    std::vector<std::byte> const payload{std::byte{1}, std::byte{2}};
    auto const ok =
        attempt({begin(begin_array, 2), wire::make_bytes(payload), low, begin(end_array)}, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(to_hex(ub::as_bytes(ok)),
                  "5b 23 55 02 5b 24 55 23 55 02 01 02 48 55 15 2d 31 38 34 34 36 37 34 34 30 37 "
                  "33 37 30 39 35 35 31 36 31 36");
    wire::event all_nines{};
    all_nines.kind = integer;
    all_nines.negative = true;
    all_nines.argument = 9999999999999999999ULL;
    BOOST_TEST_EQ(to_hex(ub::as_bytes(attempt({all_nines}, ec))),
                  "48 55 15 2d 31 30 30 30 30 30 30 30 30 30 30 30 30 30 30 30 30 30 30 30");
    // A native no-op is written as N, wherever the grammar admits one.
    wire::event noop{};
    noop.kind = native;
    noop.subtype = 'N';
    auto const kept = attempt(
        {begin(begin_map), noop, wire::make_text("a"), noop, wire::make_integer(1), begin(end_map)},
        ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(to_hex(ub::as_bytes(kept)), "7b 4e 55 01 61 4e 55 01 7d");
    // The encoder still checks the sequence and keeps its codes.
    auto const unbalanced = attempt({begin(end_array)}, ec);
    BOOST_TEST(ec == ub::errc::unexpected_close);
    BOOST_TEST(unbalanced.empty());
    attempt({begin(begin_array, 1), begin(end_array)}, ec);
    BOOST_TEST(ec == ub::errc::count_mismatch);
}

/** Overwrite a stack area, as later calls would. BOOST_NOINLINE spells noinline for every
    compiler; MSVC does not know [[gnu::noinline]] (C5030). */
BOOST_NOINLINE unsigned clobber() {
    std::array<volatile char, 256> area{};
    for (auto& c : area) {
        c = 'X';
    }
    return static_cast<unsigned char>(area[7]);
}

void transient_text_is_copied() {
    // The writer spells -2^64 in its own frame; a packet sink borrows
    // payload, so the encoder must copy H text instead of lending it.
    webcpp::wire::packet packet;
    ub::encoder<webcpp::wire::packet_sink> e{webcpp::wire::packet_sink{&packet}};
    ub::adapters::event_writer<decltype(e)> w{e};
    wire::event low{};
    low.kind = wire::event_kind::integer;
    low.negative = true;
    low.argument = ~std::uint64_t{0};
    code ec;
    wire::forward(low, w, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(clobber(), 'X');
    std::array<std::byte, 64> out{};
    auto const n = packet.copy_into(out);
    BOOST_TEST_EQ(to_hex(ub::byte_view(out.data(), n)),
                  "48 55 15 2d 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 36 31 36");
}

// The producer can reuse a single byte as soon as forward returns.
// Drain the packet only after the whole object has been accepted.
void queued_payloads() {
    wire::packet packet;
    ub::encoder e{wire::packet_sink{&packet}};
    ub::adapters::event_writer events{e};
    code ec;
    auto const send = [&](wire::event const& ev) {
        BOOST_TEST(wire::forward(ev, events, ec) == wire::flow::next);
        BOOST_TEST(!ec);
    };
    char slot{};
    auto const text = [&](char c, wire::position where) {
        slot = c;
        auto ev = wire::make_text(std::string_view(&slot, 1));
        ev.where = where;
        ev.depth = 1;
        send(ev);
    };
    send(begin(wire::event_kind::begin_map, 2));
    text('k', wire::position::key);
    text('v', wire::position::value);
    text('b', wire::position::key);
    slot = '*';
    auto binary = wire::make_bytes(ub::as_bytes(std::string_view(&slot, 1)));
    binary.where = wire::position::value;
    binary.depth = 1;
    send(binary);
    slot = '!';
    send(begin(wire::event_kind::end_map));
    BOOST_TEST(e.done());
    std::array<std::byte, 21> out{};
    BOOST_TEST_EQ(packet.copy_into(out), out.size());
    BOOST_TEST(packet.empty());
    BOOST_TEST_EQ(to_hex(out), "7b 23 55 02 55 01 6b 53 55 01 76 55 01 62 5b 24 55 23 55 01 2a");

    e.reset();
    send(wire::make_bytes({}));
    BOOST_TEST(e.done());
    auto const n = packet.copy_into(out);
    BOOST_TEST_EQ(to_hex(ub::byte_view(out).first(n)), "5b 24 55 23 55 00");
}

// Direct calls still lend stable payloads at their original addresses.
void stable_payloads() {
    struct probe_sink {
        std::vector<wire::byte_view> loans;

        void write(wire::byte_view /*input*/, code& /*ec*/) {}

        void write_borrowed(wire::byte_view value, code& /*ec*/) { loans.push_back(value); }
    };

    std::string_view const values = "kvb*";
    ub::encoder e{probe_sink{}};
    BOOST_TEST(e.begin_object({2}).has_value());
    BOOST_TEST(e.key(values.substr(0, 1)).has_value());
    BOOST_TEST(e.string(values.substr(1, 1)).has_value());
    BOOST_TEST(e.key(values.substr(2, 1)).has_value());
    BOOST_TEST(e.uint8_array(ub::as_bytes(values.substr(3, 1))).has_value());
    BOOST_TEST(e.end_object().has_value());
    auto const& loans = e.sink().loans;
    BOOST_TEST_EQ(loans.size(), values.size());
    for (std::size_t i = 0; i < loans.size() && i < values.size(); ++i) {
        BOOST_TEST_EQ(loans[i].size(), 1u);
        BOOST_TEST(loans[i].data() == ub::as_bytes(values).data() + i);
    }
}

/** Records keys and their depth; stops or skips on request. */
struct probe {
    std::string seen;
    std::size_t stop_after{static_cast<std::size_t>(-1)};
    std::size_t delivered{};
    bool skip_arrays{};

    wire::flow operator()(wire::event const& e, code& ec) {
        ++delivered;
        if (e.kind == wire::event_kind::text && e.where == wire::position::key) {
            seen += std::string(wire::as_text(e.data)) + "@" + std::to_string(e.depth) + " ";
        }
        if (e.kind == wire::event_kind::boolean && e.argument == 0) {
            ec = ub::errc::handler_error;
            return wire::flow::next;
        }
        if (skip_arrays && e.kind == wire::event_kind::begin_array) {
            return wire::flow::skip;
        }
        return delivered == stop_after ? wire::flow::stop : wire::flow::next;
    }
};

void handler_flow() {
    auto const in = hex("7b 55 01 61 5b 55 01 7b 55 01 78 5a 7d 5d 55 01 62 54 7d");
    // Not named parser: that would hide test::parser (MSVC C4459).
    using probe_parser = ub::basic_parser<ub::adapters::wire_handler<probe>>;
    {
        probe_parser p(ub::parse_options{});
        code ec;
        p.write_some(false, in, ec);
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(p.handler().visitor().seen, "a@1 x@3 b@1 ");
    }
    {
        // flow::stop suspends after the event; each call resumes with the next one.
        probe_parser p(ub::parse_options{});
        p.handler().visitor().stop_after = 3;
        code ec;
        auto const n = p.write_some(false, in, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(!p.done());
        BOOST_TEST_EQ(n, 5u);
        BOOST_TEST_EQ(p.handler().visitor().delivered, 3u);
        p.write_some(false, ub::byte_view(in).subspan(n), ec);
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
        BOOST_TEST_EQ(p.handler().visitor().seen, "a@1 x@3 b@1 ");
    }
    {
        // flow::skip consumes the array and its end, across one-byte writes.
        probe_parser p(ub::parse_options{});
        p.handler().visitor().skip_arrays = true;
        code ec;
        for (std::size_t i = 0; i < in.size() && !ec && !p.done(); ++i) {
            p.write_some(true, ub::byte_view(in).subspan(i, 1), ec);
        }
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
        BOOST_TEST_EQ(p.handler().visitor().seen, "a@1 b@1 ");
        BOOST_TEST_EQ(p.handler().visitor().delivered, 6u);
    }
    {
        // A visitor error is sticky, at the offset of the rejected event.
        probe_parser p(ub::parse_options{});
        code ec;
        auto const bad = hex("5b 54 46 5d");
        p.write_some(false, bad, ec);
        BOOST_TEST(ec == ub::errc::handler_error);
        BOOST_TEST_EQ(p.error_offset(), 2u);
        p.write_some(false, bad, ec);
        BOOST_TEST(ec == ub::errc::handler_error);
    }
}

void generic_events_of_the_parser() {
    // The parser's generic events equal the cursor's, offsets included.
    auto const in = hex("4e 7b 55 01 61 5b 24 55 23 55 02 01 02 55 01 62 48 55 03 31 2e 35 7d 4e");

    struct recorder {
        std::vector<wire::event> events;
        std::vector<std::string> payloads;

        wire::flow operator()(wire::event const& e, code& /*ec*/) {
            events.push_back(e);
            payloads.emplace_back(wire::as_text(e.data));
            return wire::flow::next;
        }
    };

    ub::basic_parser<ub::adapters::wire_handler<recorder>> p(ub::parse_options{});
    code ec;
    auto const n = p.write_some(false, in, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(n, in.size() - 1);
    ub::cursor c(in);
    std::size_t i = 0;
    auto const& got = p.handler().visitor();
    for (; !c.done(); ++i) {
        auto const e = c.wire_event();
        if (!BOOST_TEST(i < got.events.size())) {
            break;
        }
        auto const& g = got.events[i];
        BOOST_TEST(g.kind == e.kind);
        BOOST_TEST(g.where == e.where);
        BOOST_TEST_EQ(g.depth, e.depth);
        BOOST_TEST_EQ(g.offset, e.offset);
        BOOST_TEST(g.count == e.count);
        BOOST_TEST_EQ(g.subtype, e.subtype);
        BOOST_TEST_EQ(g.argument, e.argument);
        BOOST_TEST_EQ(got.payloads[i], std::string(wire::as_text(e.data)));
        c.next(ec);
    }
    BOOST_TEST_EQ(i, got.events.size());
    BOOST_TEST_EQ(got.events.size(), 9u);
}

}  // namespace

int main() {
    canonical_inputs();
    values_kept_encoding_changed();
    lossy_forwards();
    transient_text_is_copied();
    queued_payloads();
    stable_payloads();
    handler_flow();
    generic_events_of_the_parser();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
