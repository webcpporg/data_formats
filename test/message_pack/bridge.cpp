// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The bridge: generic events of the cursor forwarded through wire::forward
// into the library's own encoder reproduce input in minimal formats byte
// for byte, and any other input as its minimal equivalent; every event the
// format cannot represent is refused with unsupported_value and nothing is
// written for it.

#include "support/common.hpp"

#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace test;
namespace wire = webcpp::wire;
namespace adapters = mp::adapters;

/** Forward every event of the cursor into a fresh encoder. */
bytes forwarded(bytes const& input, error_code& ec) {
    mp::cursor in(input);
    bytes out;
    mp::encoder writer{mp::append_sink<bytes>(out)};
    adapters::event_writer events{writer};
    wire::encoder_visitor<adapters::event_writer<decltype(writer)>> visitor{events};
    ec.clear();
    auto const status = wire::drive(in, visitor, ec);
    if (!ec && status == wire::drive_status::completed && !writer.finish()) {
        ec = writer.error();
    }
    return out;
}

// Inputs in minimal formats: every family, keys of every kind, NaN payloads,
// signed zeroes, reserved and application extensions and the three timestamps.
constexpr auto canonical = std::to_array<std::string_view>({
    "c0",
    "c2",
    "c3",
    "00",
    "7f",
    "cc 80",
    "cd 01 00",
    "ce 00 01 00 00",
    "cf 00 00 00 01 00 00 00 00",
    "cf ff ff ff ff ff ff ff ff",
    "ff",
    "e0",
    "d0 df",
    "d1 ff 7f",
    "d2 ff ff 7f ff",
    "d3 80 00 00 00 00 00 00 00",
    "ca 7f 80 00 01",
    "ca ff c0 00 01",
    "ca 80 00 00 00",
    "cb 7f f0 00 00 00 00 00 01",
    "cb 80 00 00 00 00 00 00 00",
    "cb 3f b9 99 99 99 99 99 9a",
    "a0",
    "a3 61 00 ff",
    "c4 00",
    "c4 03 00 01 02",
    "d4 01 aa",
    "d8 80 00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f",
    "c7 00 7f",
    "c7 03 fe aa bb cc",
    "d6 ff 00 00 00 01",
    "d7 ff 00 00 00 04 00 00 00 01",
    "c7 0c ff 1d cd 65 00 ff ff ff ff ff ff ff ff",
    "90",
    "80",
    "93 01 92 a1 61 c0 80",
    "85 c0 c0 01 c2 a1 61 c3 c4 01 00 90 90 81 80 d4 05 00",
    "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a",
});

void lossless() {
    for (auto const text : canonical) {
        auto const input = hex(text);
        error_code ec;
        auto const out = forwarded(input, ec);
        if (!BOOST_TEST(!ec)) {
            std::println("{}: {}", std::string(text), ec.message());
        }
        BOOST_TEST_EQ(hex_of(out), hex_of(input));
    }
    // Long values in minimal formats too.
    auto const long_str = join(hex("d9 20"), repeat(32, 0x61));
    auto const long_bin = join(hex("c5 01 00"), repeat(256, 0x00));
    auto array = hex("dc 00 10");
    for (int i = 0; i < 16; ++i) {
        array.push_back(std::byte{0xc0});
    }
    for (auto const& input : {long_str, long_bin, array}) {
        error_code ec;
        BOOST_TEST(forwarded(input, ec) == input);
        BOOST_TEST(!ec);
    }
}

void minimal_equivalent() {
    // Non-minimal widths become the minimal ones: the values survive, the widths do not.
    struct width_case {
        std::string_view in;
        std::string_view out;
    };

    constexpr auto cases = std::to_array<width_case>({
        {.in = "d0 05", .out = "05"},
        {.in = "cd 00 ff", .out = "cc ff"},
        {.in = "d9 01 61", .out = "a1 61"},
        {.in = "c5 00 00", .out = "c4 00"},
        {.in = "dc 00 01 c0", .out = "91 c0"},
        {.in = "df 00 00 00 01 a1 61 61", .out = "81 a1 61 61"},
        {.in = "c7 01 01 aa", .out = "d4 01 aa"},
        {.in = "c7 04 ff 00 00 00 00", .out = "d6 ff 00 00 00 00"},
    });
    for (auto const& c : cases) {
        error_code ec;
        BOOST_TEST_EQ(hex_of(forwarded(hex(c.in), ec)), hex_of(hex(c.out)));
        BOOST_TEST(!ec);
    }
}

/** A cursor over recorded generic events. */
class vector_cursor {
    std::vector<wire::event> events_;
    std::size_t at_{};

public:
    explicit vector_cursor(std::vector<wire::event> events) : events_(std::move(events)) {}

    [[nodiscard]] bool done() const { return at_ == events_.size(); }

    [[nodiscard]] wire::event current() const { return events_[at_]; }

    void next(error_code& /*unused*/) { ++at_; }
};

wire::event event_of(wire::event_kind kind) {
    wire::event e{};
    e.kind = kind;
    return e;
}

// Only the packet survives until delivery. Every event reuses the same input slot.
void queued_events() {
    wire::packet packet;
    mp::encoder writer{wire::packet_sink{&packet}};
    adapters::event_writer<decltype(writer)&> events{writer};
    error_code ec;
    char slot = 'a';
    auto const send = [&](wire::event item, char c) {
        slot = c;
        item.data = wire::as_bytes(std::string_view(&slot, 1));
        wire::forward(item, events, ec);
        BOOST_TEST(!ec);
        slot = '?';
    };
    auto array = event_of(wire::event_kind::begin_array);
    array.count = 5;
    wire::forward(array, events, ec);
    BOOST_TEST(!ec);
    for (auto const kind : {wire::event_kind::text, wire::event_kind::bytes}) {
        auto item = event_of(kind);
        send(item, 'a');
        item.count = 2;
        item.partial = true;
        send(item, 'b');
        item.argument = 1;
        item.partial = false;
        send(item, 'c');
    }
    auto ext = event_of(wire::event_kind::extension);
    ext.subtype = 7;
    send(ext, 'd');
    wire::forward(event_of(wire::event_kind::end_array), events, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(writer.done());
    auto const expected = hex("95 a1 61 a2 62 63 c4 01 61 c4 02 62 63 d4 07 64");
    bytes actual(expected.size());
    BOOST_TEST_EQ(packet.copy_into(actual), expected.size());
    BOOST_TEST(packet.empty());
    BOOST_TEST_EQ(hex_of(actual), hex_of(expected));
}

void refused_opening() {
    std::array<std::byte, 1> storage{};
    mp::encoder writer{mp::span_sink(storage)};
    adapters::event_writer events{writer};
    error_code ec;
    auto part = wire::make_text("a");
    part.partial = true;
    part.count = 3;
    wire::forward(part, events, ec);
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    BOOST_TEST_EQ(events.fragments.remaining, 0u);
    BOOST_TEST_EQ(writer.sink().position(), 0u);
    BOOST_TEST_EQ(writer.bytes_written(), 0u);
    BOOST_TEST(storage[0] == std::byte{});
    writer.reset();
    ec.clear();
    part.count = std::uint64_t{1} << 32u;
    wire::forward(part, events, ec);
    BOOST_TEST(ec == mp::errc::length_overflow);
    BOOST_TEST_EQ(writer.sink().position(), 0u);
}

void refusals() {
    std::vector<wire::event> lossy;
    lossy.push_back(event_of(wire::event_kind::undefined));
    auto decimal = event_of(wire::event_kind::decimal);
    decimal.data = wire::as_bytes("18446744073709551616");
    lossy.push_back(decimal);
    auto tag = event_of(wire::event_kind::tag);
    tag.argument = 1;
    lossy.push_back(tag);
    auto native = event_of(wire::event_kind::native);
    native.subtype = 1;
    lossy.push_back(native);
    auto half = event_of(wire::event_kind::floating);
    half.width = 16;
    half.argument = 0x3c00;
    lossy.push_back(half);
    auto fragment = wire::make_text("ab");
    fragment.partial = true;
    lossy.push_back(fragment);
    lossy.push_back(event_of(wire::event_kind::begin_array));  // count unknown
    lossy.push_back(event_of(wire::event_kind::begin_map));    // count unknown
    auto below = event_of(wire::event_kind::integer);
    below.negative = true;
    below.argument = 0x8000000000000000ULL;  // -(2^63) - 1
    lossy.push_back(below);
    auto wide_type = event_of(wire::event_kind::extension);
    wide_type.subtype = 200;
    lossy.push_back(wide_type);

    for (auto const& e : lossy) {
        bytes out;
        mp::encoder writer{mp::append_sink<bytes>(out)};
        adapters::event_writer events{writer};
        error_code ec;
        auto const step = wire::forward(e, events, ec);
        BOOST_TEST(step == wire::flow::next);
        BOOST_TEST(ec == wire::errc::unsupported_value);
        BOOST_TEST(out.empty());
        BOOST_TEST_EQ(writer.bytes_written(), 0u);

        // Through a pump, the refusal stops it on the event.
        vector_cursor in({e});
        wire::encoder_visitor<adapters::event_writer<decltype(writer)>> visitor{events};
        error_code pumped;
        BOOST_TEST(wire::drive(in, visitor, pumped) == wire::drive_status::failed);
        BOOST_TEST(pumped == wire::errc::unsupported_value);
        BOOST_TEST(!in.done());
    }

    // The writer's own refusals stay in the encoder, still in Wire's category.
    for (auto const& e : {
             half,
             event_of(wire::event_kind::begin_array),
             event_of(wire::event_kind::begin_map),
             below,
             wide_type,
         }) {
        bytes out;
        mp::encoder writer{mp::append_sink<bytes>(out)};
        adapters::event_writer events{writer};
        error_code ec;
        wire::forward(e, events, ec);
        BOOST_TEST(writer.error() == wire::errc::unsupported_value);
        BOOST_TEST(writer.error().category() ==
                   wire::make_error_code(wire::errc::success).category());
        BOOST_TEST(out.empty());
    }

    // The smallest integer and the extreme extension types are accepted.
    bytes out;
    mp::encoder writer{mp::append_sink<bytes>(out)};
    adapters::event_writer events{writer};
    error_code ec;
    auto least = event_of(wire::event_kind::integer);
    least.negative = true;
    least.argument = 0x7fffffffffffffffULL;
    auto array = event_of(wire::event_kind::begin_array);
    array.count = 3;
    auto low = event_of(wire::event_kind::extension);
    low.subtype = -128;
    auto high = low;
    high.subtype = 127;
    for (auto const& e : {array, least, low, high, event_of(wire::event_kind::end_array)}) {
        wire::forward(e, events, ec);
        BOOST_TEST(!ec);
    }
    BOOST_TEST_EQ(hex_of(out), "93d38000000000000000c70080c7007f");
    // An encoder failure keeps the encoder's own code.
    auto const extra = event_of(wire::event_kind::null);
    wire::forward(extra, events, ec);
    BOOST_TEST(ec == mp::errc::trailing_data);
}

}  // namespace

int main() {
    lossless();
    minimal_equivalent();
    queued_events();
    refused_opening();
    refusals();
    return boost::report_errors();
}
