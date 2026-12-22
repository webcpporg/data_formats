// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/adapters/handler.hpp>
#include <webcpp/data_formats/cbor/cursor.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <string_view>

namespace cbor = webcpp::data_formats::cbor;

namespace {

struct trace {
    std::array<cbor::event_kind, 64> kinds{};
    std::size_t count{};
    std::array<char, 32> text{};
    std::size_t text_size{};

    void append(cbor::event_view const& event) {
        if (event.type() == cbor::event_kind::text_part) {
            const auto part = event.as_text_part();
            if (!BOOST_TEST(part.has_value())) {
                return;
            }
            for (char const value : *part) {
                if (text_size < text.size()) {
                    text[text_size++] = value;
                }
            }
        } else if ((event.type() != cbor::event_kind::bytes_part) && (count < kinds.size())) {
            kinds[count++] = event.type();
        }
    }
};

auto parser_for(trace& events, bool stop_every_event = false) {
    return cbor::basic_parser(cbor::adapters::event_handler(
        [&events,
         stop_every_event](cbor::event_view const& event) -> cbor::result<cbor::event_action> {
            events.append(event);
            return stop_every_event ? cbor::event_action::stop : cbor::event_action::proceed;
        }));
}

constexpr auto fragmented_text = std::to_array<std::uint8_t>({
    0x82,
    1,
    0x7f,
    0x62,
    0xc3,
    0xa9,
    0x61,
    'x',
    0xff,
});

void expect_trace(trace const& events) {
    constexpr std::array expected{
        cbor::event_kind::document_begin,   cbor::event_kind::begin_array,
        cbor::event_kind::unsigned_integer, cbor::event_kind::begin_text,
        cbor::event_kind::begin_text_chunk, cbor::event_kind::end_text_chunk,
        cbor::event_kind::begin_text_chunk, cbor::event_kind::end_text_chunk,
        cbor::event_kind::end_text,         cbor::event_kind::end_array,
        cbor::event_kind::document_end,
    };
    if (!BOOST_TEST_EQ(events.count, expected.size())) {
        return;
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
        BOOST_TEST(events.kinds[i] == expected[i]);
    }
    BOOST_TEST_EQ(std::string_view(events.text.data(), events.text_size), "\xc3\xa9x");
}

void every_transport_split_preserves_semantic_events() {
    // Scenario: every transport split preserves semantic events.
    // Given a fragmented text array split at every transport boundary.
    // When feed each pair of spans and then one byte at a time.
    // Then semantic events and concatenated valid text remain identical.

    // Scenario A14: UTF-8 may cross transport writes while encoded chunk events
    // stay stable.
    for (std::size_t split = 0; split <= fragmented_text.size(); ++split) {
        trace events;
        auto parser = parser_for(events);
        const auto first = parser.write_some(cbor::bytes_view(fragmented_text).first(split));
        if (!BOOST_TEST(first.has_value())) {
            return;
        }
        BOOST_TEST_EQ(first->consumed, split);
        if (split != fragmented_text.size()) {
            BOOST_TEST(first->status == cbor::parse_status::need_input);
            const auto second = parser.write_some(cbor::bytes_view(fragmented_text).subspan(split));
            if (!BOOST_TEST(second.has_value())) {
                return;
            }
            BOOST_TEST_EQ(second->consumed, fragmented_text.size() - split);
            BOOST_TEST(second->status == cbor::parse_status::item_complete);
        } else {
            BOOST_TEST(first->status == cbor::parse_status::item_complete);
        }
        BOOST_TEST(parser.finish().has_value());
        expect_trace(events);
    }
    trace events;
    auto parser = parser_for(events);
    for (std::size_t i = 0; i < fragmented_text.size(); ++i) {
        const auto result = parser.write_some(cbor::bytes_view(fragmented_text).subspan(i, 1));
        if (!BOOST_TEST(result.has_value())) {
            return;
        }
        BOOST_TEST_EQ(result->consumed, 1U);
    }
    BOOST_TEST(parser.finish().has_value());
    expect_trace(events);
}

void stopping_accepts_each_event_exactly_once() {
    // Scenario: stopping accepts each event exactly once.
    // Given a receiver that stops after every event.
    // When resume using only the reported consumed bytes.
    // Then each accepted event occurs once, including zero-byte completions.

    // Scenario: every event can suspend, including document_end and zero-byte
    // chunk ends.
    trace events;
    auto parser = parser_for(events, true);
    std::size_t position = 0;
    bool complete = false;
    for (std::size_t iteration = 0; iteration < 64; ++iteration) {
        const auto result = parser.write_some(cbor::bytes_view(fragmented_text).subspan(position));
        if (!BOOST_TEST(result.has_value())) {
            return;
        }
        position += result->consumed;
        if (result->status == cbor::parse_status::item_complete) {
            complete = true;
            BOOST_TEST_EQ(result->consumed, 0U);
            break;
        }
        BOOST_TEST(result->status == cbor::parse_status::stopped);
    }
    BOOST_TEST(complete);
    BOOST_TEST_EQ(position, fragmented_text.size());
    BOOST_TEST(parser.finish().has_value());
    expect_trace(events);
}

void incomplete_and_stopped_finish_errors_are_sticky() {
    // Scenario: incomplete and stopped finish errors are sticky.
    // Given an incomplete root and a suspended receiver.
    // When finish early and attempt later writes.
    // Then the first error remains sticky until reset.

    constexpr std::array<std::uint8_t, 4> truncated{0x83, 1, 2, 0x18};
    trace events;
    auto parser = parser_for(events);
    const auto progress = parser.write_some(truncated);
    if (!BOOST_TEST(progress.has_value())) {
        return;
    }
    BOOST_TEST(progress->status == cbor::parse_status::need_input);
    const auto eof = parser.finish();
    if (BOOST_TEST(eof.has_error())) {
        BOOST_TEST(eof.error().code == cbor::errc::unexpected_eof);
        BOOST_TEST_EQ(*eof.error().offset, 4U);
        BOOST_TEST_EQ(*eof.error().item_offset, 3U);
        BOOST_TEST_EQ(eof.error().path[0].index, 2U);
    }
    const auto sticky = parser.write_some({});
    if (BOOST_TEST(sticky.has_error())) {
        BOOST_TEST(sticky.error().code == cbor::errc::unexpected_eof);
    }
    trace stopped_events;
    auto stopped = parser_for(stopped_events, true);
    const auto initial = stopped.write_some(truncated);
    if (!BOOST_TEST(initial.has_value())) {
        return;
    }
    BOOST_TEST(initial->status == cbor::parse_status::stopped);
    const auto premature = stopped.finish();
    if (BOOST_TEST(premature.has_error())) {
        BOOST_TEST(premature.error().code == cbor::errc::invalid_state);
    }
    const auto count = stopped_events.count;
    stopped.reset();
    BOOST_TEST_EQ(stopped_events.count, count);
}

void cursor_uses_the_same_events_and_explicit_sequence_framing() {
    // Scenario: cursor uses the same events and explicit sequence framing.
    // Given complete-buffer single-root and sequence fixtures.
    // When pull events until completion or error.
    // Then events match the parser and extra roots require sequence framing.

    cbor::bytes_cursor cursor(fragmented_text);
    trace events;
    for (;;) {
        const auto next = cursor.next();
        if (!BOOST_TEST(next.has_value())) {
            return;
        }
        if (!*next) {
            break;
        }
        events.append(**next);
    }
    expect_trace(events);
    constexpr std::array<std::uint8_t, 2> roots{1, 2};
    cbor::bytes_cursor single(roots);
    bool trailing = false;
    for (std::size_t i = 0; i < 8; ++i) {
        const auto next = single.next();
        if (!next) {
            BOOST_TEST(next.error().code == cbor::errc::trailing_data);
            BOOST_TEST_EQ(*next.error().offset, 1U);
            trailing = true;
            break;
        }
    }
    BOOST_TEST(trailing);
    const auto repeated = single.next();
    if (BOOST_TEST(repeated.has_error())) {
        BOOST_TEST(repeated.error().code == cbor::errc::trailing_data);
    }
    cbor::bytes_cursor sequence(roots, cbor::read_options(), cbor::cursor_mode::sequence);
    std::uint64_t expected = 1;
    for (;;) {
        const auto next = sequence.next();
        if (!BOOST_TEST(next.has_value())) {
            return;
        }
        if (!*next) {
            break;
        }
        if ((**next).type() == cbor::event_kind::unsigned_integer) {
            BOOST_TEST_EQ(*(**next).as_uint64(), expected);
            BOOST_TEST_EQ((**next).location().offset, expected - 1);
            ++expected;
        }
    }
    BOOST_TEST_EQ(expected, 3U);
    cbor::bytes_cursor empty(cbor::bytes_view(), cbor::read_options(), cbor::cursor_mode::sequence);
    const auto end = empty.next();
    if (BOOST_TEST(end.has_value())) {
        BOOST_TEST(!end->has_value());
    }
}

void tagged_string_failures_retain_the_tagged_item_start() {
    // Scenario: tagged string failures retain the tagged item start.
    // Given truncated or invalid tagged string payloads.
    // When parse or traverse the affected item.
    // Then diagnostics retain the tagged outer item start.

    // Scenario A18: public parser diagnostics include the leading tag of a
    // definite string.
    struct fixture {
        std::array<std::uint8_t, 4> bytes;
        std::size_t size;
        cbor::errc error;
        std::size_t offset;
    };

    constexpr std::array cases{
        fixture{
            .bytes = {0xc0, 0x62, 0xc0, 0x80},
            .size = 4,
            .error = cbor::errc::invalid_utf8,
            .offset = 2,
        },
        fixture{
            .bytes = {0xc0, 0x42, 0x00, 0x00},
            .size = 3,
            .error = cbor::errc::unexpected_eof,
            .offset = 3,
        },
        fixture{
            .bytes = {0xc0, 0x61, 0xc3, 0x00},
            .size = 3,
            .error = cbor::errc::invalid_utf8,
            .offset = 3,
        },
    };
    for (auto const& fixture : cases) {
        trace events;
        auto parser = parser_for(events);
        const auto progress =
            parser.write_some(cbor::bytes_view(fixture.bytes).first(fixture.size));
        cbor::result<void> const terminal =
            progress ? parser.finish() : cbor::result<void>(progress.error());
        if (!BOOST_TEST(terminal.has_error())) {
            return;
        }
        BOOST_TEST(terminal.error().code == fixture.error);
        BOOST_TEST_EQ(*terminal.error().offset, fixture.offset);
        BOOST_TEST_EQ(*terminal.error().item_offset, 0U);
    }
}

void scalar_tag_container_and_binary_fixtures_accept_every_split() {
    // Scenario: scalar tag container and binary fixtures accept every split.
    // Given literal scalar, tag, container and byte-string fixtures.
    // When parse at every possible transport split.
    // Then completion and event semantics are independent of transport
    // boundaries.

    // RFC 8949 well-formed values with literal expected callback sequences.
    using event = cbor::event_kind;

    struct fixture {
        std::array<std::uint8_t, 5> bytes;
        std::size_t size;
        std::array<event, 8> events;
        std::size_t count;
    };

    constexpr std::array cases{
        fixture{
            .bytes = {1},
            .size = 1,
            .events = {event::document_begin, event::unsigned_integer, event::document_end},
            .count = 3,
        },
        fixture{
            .bytes = {0x18, 1},
            .size = 2,
            .events = {event::document_begin, event::unsigned_integer, event::document_end},
            .count = 3,
        },
        fixture{
            .bytes = {0xc0, 1},
            .size = 2,
            .events =
                {
                    event::document_begin,
                    event::tag,
                    event::unsigned_integer,
                    event::document_end,
                },
            .count = 4,
        },
        fixture{
            .bytes = {0xa1, 1, 2},
            .size = 3,
            .events =
                {
                    event::document_begin,
                    event::begin_map,
                    event::unsigned_integer,
                    event::unsigned_integer,
                    event::end_map,
                    event::document_end,
                },
            .count = 6,
        },
        fixture{
            .bytes = {0x9f, 1, 0xff},
            .size = 3,
            .events =
                {
                    event::document_begin,
                    event::begin_array,
                    event::unsigned_integer,
                    event::end_array,
                    event::document_end,
                },
            .count = 5,
        },
        fixture{
            .bytes = {0x5f, 0x41, 0, 0xff},
            .size = 4,
            .events =
                {
                    event::document_begin,
                    event::begin_bytes,
                    event::begin_bytes_chunk,
                    event::end_bytes_chunk,
                    event::end_bytes,
                    event::document_end,
                },
            .count = 6,
        },
        fixture{
            .bytes = {0x60},
            .size = 1,
            .events =
                {
                    event::document_begin,
                    event::begin_text,
                    event::begin_text_chunk,
                    event::end_text_chunk,
                    event::end_text,
                    event::document_end,
                },
            .count = 6,
        },
        fixture{
            .bytes = {0x7f, 0xff},
            .size = 2,
            .events =
                {
                    event::document_begin,
                    event::begin_text,
                    event::end_text,
                    event::document_end,
                },
            .count = 4,
        },
    };
    for (auto const& fixture : cases) {
        for (std::size_t split = 0; split <= fixture.size; ++split) {
            trace events;
            auto parser = parser_for(events);
            const auto bytes = cbor::bytes_view(fixture.bytes).first(fixture.size);
            const auto first = parser.write_some(bytes.first(split));
            if (!BOOST_TEST(first.has_value())) {
                return;
            }
            if (split < fixture.size) {
                const auto second = parser.write_some(bytes.subspan(split));
                if (!BOOST_TEST(second.has_value())) {
                    return;
                }
                BOOST_TEST(second->status == cbor::parse_status::item_complete);
            }
            BOOST_TEST(parser.finish().has_value());
            if (!BOOST_TEST_EQ(events.count, fixture.count)) {
                return;
            }
            for (std::size_t i = 0; i < fixture.count; ++i) {
                BOOST_TEST(events.kinds[i] == fixture.events[i]);
            }
        }
    }
}

}  // namespace

int main() {
    tagged_string_failures_retain_the_tagged_item_start();
    scalar_tag_container_and_binary_fixtures_accept_every_split();
    every_transport_split_preserves_semantic_events();
    stopping_accepts_each_event_exactly_once();
    incomplete_and_stopped_finish_errors_are_sticky();
    cursor_uses_the_same_events_and_explicit_sequence_framing();
    return boost::report_errors();
}
