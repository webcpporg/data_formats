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
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;

namespace {

using kind = cbor::event_kind;
using path = cbor::path_kind;
using stage = cbor::error_stage;
using mode = cbor::cursor_mode;

struct expected_event {
    kind type;
    std::size_t offset;
    std::size_t item;
    std::size_t consumed;
    std::optional<std::uint64_t> argument{};
    bool non_preferred{};

    constexpr expected_event(kind event, std::size_t position, std::size_t start,
                             std::size_t progress, std::optional<std::uint64_t> payload = {},
                             bool wide = false)
        : type(event),
          offset(position),
          item(start),
          consumed(progress),
          argument(payload),
          non_preferred(wide) {}
};

// The first root is 42. The second has a wide tag, a wide array count,
// two indefinite strings, a tagged integer and binary16 negative zero.
constexpr auto message = std::to_array<std::uint8_t>({
    0x18, 42,   0xd8, 0,    0x98, 4,    0x5f, 0x40, 0x58, 2, 0xa5, 0x5a, 0xff, 0x7f,
    0x62, 0xc3, 0xa9, 0x61, '!',  0xff, 0xd8, 24,   0x18, 1, 0xf9, 0x80, 0,
});
constexpr std::size_t origin = 2;
constexpr auto body = cbor::bytes_view(message).subspan(origin);

// Positions are relative to the second root. Consumption includes an
// accepted head or fragment even when the consumer stops immediately.
constexpr auto events = std::to_array<expected_event>({
    {kind::document_begin, 0, 0, 0},
    {kind::tag, 0, 0, 2, 0, true},
    {kind::begin_array, 2, 0, 4, 4, true},
    {kind::begin_bytes, 4, 4, 5},
    {kind::begin_bytes_chunk, 5, 5, 6, 0},
    {kind::end_bytes_chunk, 6, 5, 6},
    {kind::begin_bytes_chunk, 6, 6, 8, 2, true},
    {kind::bytes_part, 8, 6, 10, 2},
    {kind::end_bytes_chunk, 10, 6, 10},
    {kind::end_bytes, 11, 4, 11, 2},
    {kind::begin_text, 11, 11, 12},
    {kind::begin_text_chunk, 12, 12, 13, 2},
    {kind::text_part, 13, 12, 15, 2},
    {kind::end_text_chunk, 15, 12, 15},
    {kind::begin_text_chunk, 15, 15, 16, 1},
    {kind::text_part, 16, 15, 17, 1},
    {kind::end_text_chunk, 17, 15, 17},
    {kind::end_text, 18, 11, 18, 3},
    {kind::tag, 18, 18, 20, 24},
    {kind::unsigned_integer, 20, 18, 22, 1, true},
    {kind::floating_point, 22, 22, 25, 0x8000},
    {kind::end_array, 25, 0, 25, 4},
    {kind::document_end, 25, 0, 25},
});

template <typename Part>
void check_fragment(Part const& part, expected_event const& expected) {
    if (!BOOST_TEST(part.has_value())) {
        return;
    }
    BOOST_TEST(expected.argument == part->size());
    BOOST_TEST(static_cast<void const*>(part->data()) == body.subspan(expected.offset).data());
}

void check_event(cbor::event_view const& event, expected_event const& expected, std::size_t base) {
    if (!BOOST_TEST(event.type() == expected.type)) {
        return;
    }
    auto const location = event.location();
    BOOST_TEST_EQ(location.offset, base + expected.offset);
    BOOST_TEST_EQ(location.item_offset, base + expected.item);
    BOOST_TEST_EQ(location.non_preferred, expected.non_preferred);
    switch (expected.type) {
        case kind::begin_array:
        case kind::begin_bytes:
        case kind::begin_text: {
            auto const count = event.as_count();
            BOOST_TEST(count && *count == expected.argument);
            break;
        }
        case kind::bytes_part: check_fragment(event.as_bytes_part(), expected); break;
        case kind::text_part: check_fragment(event.as_text_part(), expected); break;
        case kind::floating_point: {
            auto const value = event.as_float_bits();
            if (BOOST_TEST(value.has_value())) {
                BOOST_TEST(value->width == cbor::float_width::binary16);
                BOOST_TEST(expected.argument == value->bits);
            }
            break;
        }
        default:
            if (expected.argument) {
                auto const value = event.as_uint64();
                BOOST_TEST(value && *value == expected.argument);
            }
            break;
    }
}

struct stop_once {
    std::size_t stop;
    std::size_t accepted{};

    cbor::result<cbor::event_action> operator()(cbor::event_view const& value) {
        if (BOOST_TEST(accepted < events.size())) {
            check_event(value, events[accepted], 0);
        }
        ++accepted;
        return accepted == stop ? cbor::event_action::stop : cbor::event_action::proceed;
    }
};

void pause_at_each_boundary() {
    // Given the second root alone, let just one callback request a pause.
    // Resumption receives exactly the unconsumed suffix, even at document end.
    for (std::size_t index = 0; index < events.size(); ++index) {
        cbor::basic_parser parser(cbor::adapters::event_handler(stop_once{.stop = index + 1}),
                                  cbor::read_options{.max_items = 11});
        auto const paused = parser.write_some(body);
        if (!BOOST_TEST(paused.has_value())) {
            return;
        }
        BOOST_TEST(paused->status == cbor::parse_status::stopped);
        BOOST_TEST_EQ(parser.handler().consumer().accepted, index + 1);
        if (!BOOST_TEST_EQ(paused->consumed, events[index].consumed)) {
            return;
        }
        auto const resumed = parser.write_some(body.subspan(paused->consumed));
        if (BOOST_TEST(resumed.has_value())) {
            BOOST_TEST(resumed->status == cbor::parse_status::item_complete);
            BOOST_TEST_EQ(resumed->consumed, body.size() - paused->consumed);
        }
        BOOST_TEST_EQ(parser.handler().consumer().accepted, events.size());
        BOOST_TEST(parser.finish().has_value());
    }
}

template <typename Traits>
bool accept(cbor::basic_cursor<Traits>& cursor, std::initializer_list<kind> expected) {
    for (auto const type : expected) {
        auto const next = cursor.next();
        if (!BOOST_TEST(next && *next && (**next).type() == type)) {
            return false;
        }
    }
    return true;
}

template <typename Traits>
bool first_root(cbor::basic_cursor<Traits>& cursor) {
    return accept(cursor, {kind::document_begin, kind::unsigned_integer, kind::document_end});
}

void normal_end(cbor::bytes_cursor& cursor) {
    for (int attempt = 0; attempt != 2; ++attempt) {
        auto const end = cursor.next();
        BOOST_TEST(end && !*end);
    }
}

bool pull(cbor::bytes_cursor& cursor, std::size_t begin, std::size_t end) {
    for (auto index = begin; index < end; ++index) {
        auto const next = cursor.next();
        if (!BOOST_TEST(next && *next)) {
            return false;
        }
        check_event(**next, events[index], origin);
    }
    return true;
}

void copies_keep_independent_state() {
    // Copy after a chunk head, then discard the original while its fragment is borrowed.
    cbor::bytes_cursor cursor(message, {.max_items = 12}, mode::sequence);
    if (!first_root(cursor) || !pull(cursor, 0, 7)) {
        return;
    }
    auto copy = cursor;
    auto const part = cursor.next();
    if (!BOOST_TEST(part && *part)) {
        return;
    }
    cursor.reset({});
    normal_end(cursor);
    if (!pull(copy, 7, events.size())) {
        return;
    }
    normal_end(copy);
    check_event(**part, events[7], origin);
    auto const mismatch = (**part).as_text_part();
    if (BOOST_TEST(mismatch.has_error())) {
        BOOST_TEST(mismatch.error().code == cbor::errc::type_mismatch);
        BOOST_TEST(mismatch.error().stage == stage::conversion);
        BOOST_TEST(mismatch.error().offset == 10);
        BOOST_TEST(mismatch.error().item_offset == 8);
    }
}

template <class Range>
concept reset_input = requires(cbor::bytes_cursor& cursor, Range&& input) {
    cursor.reset(std::forward<Range>(input));
};

template <class Range>
concept reset_with_options = requires(cbor::bytes_cursor& cursor, Range&& input) {
    cursor.reset(std::forward<Range>(input), cbor::read_options(), mode::single);
};

static_assert(std::is_nothrow_copy_constructible_v<cbor::bytes_cursor>);
static_assert(std::is_nothrow_copy_assignable_v<cbor::bytes_cursor>);
static_assert(std::is_nothrow_move_constructible_v<cbor::bytes_cursor>);
static_assert(std::is_nothrow_move_assignable_v<cbor::bytes_cursor>);

using owned_input = std::vector<std::uint8_t>;
static_assert(reset_input<owned_input&> && reset_with_options<owned_input&>);
static_assert(reset_input<cbor::bytes_view> && reset_with_options<cbor::bytes_view>);
static_assert(!reset_input<owned_input> && !reset_with_options<owned_input>);

void moves_preserve_open_frames() {
    // Exercise both sides of a public move. The destination already has different open frames.
    auto const construct = []<typename Reader>(Reader& source) {
        return Reader(std::move(source));
    };
    auto const assign = [](auto& target, auto& source) { target = std::move(source); };

    constexpr std::size_t fragment = 12;
    static_assert(events[fragment].type == kind::text_part);
    cbor::bytes_cursor cursor(message, {.max_items = 12}, mode::sequence);
    cbor::bytes_cursor active(body, {.max_items = 3});
    if (first_root(cursor) && pull(cursor, 0, fragment) &&
        accept(active, {kind::document_begin, kind::tag, kind::begin_array, kind::begin_bytes})) {
        auto moved = construct(cursor);
        assign(active, moved);
        for (auto* reader : {&active, &moved, &cursor}) {
            if (pull(*reader, fragment, events.size())) {
                normal_end(*reader);
            }
        }
    }

    // The value-owned consumer retains its counter across moves. Split the two-byte UTF-8
    // scalar inside the first chunk of an indefinite text string in the tagged array.
    struct split_text {
        std::size_t accepted{};

        cbor::result<cbor::event_action> operator()(cbor::event_view const& value) {
            auto const index = accepted++;
            auto const slot = index <= fragment ? index : index - 1;
            if (!BOOST_TEST(slot < events.size())) {
                return cbor::event_action::stop;
            }
            auto expected = events[slot];
            if (slot == fragment) {
                expected.offset += index - fragment;
                expected.argument = 1;
            }
            check_event(value, expected, 0);
            return index == fragment ? cbor::event_action::stop : cbor::event_action::proceed;
        }
    };

    constexpr auto split = events[fragment].offset + 1;
    constexpr auto bytes_head = events[6].consumed;
    static_assert(events[6].type == kind::begin_bytes_chunk);
    cbor::basic_parser parser(cbor::adapters::event_handler(split_text{}));
    cbor::basic_parser pending(cbor::adapters::event_handler(split_text{}));
    auto const paused = parser.write_some(body.first(split));
    auto const waiting = pending.write_some(body.first(bytes_head));
    if (!BOOST_TEST(paused && paused->status == cbor::parse_status::stopped &&
                    paused->consumed == split) ||
        !BOOST_TEST(waiting && waiting->status == cbor::parse_status::need_input &&
                    waiting->consumed == bytes_head)) {
        return;
    }

    auto transferred = construct(parser);
    assign(pending, transferred);
    for (auto* reader : {&pending, &transferred, &parser}) {
        BOOST_TEST_EQ(reader->handler().consumer().accepted, fragment + 1);
        auto const done = reader->write_some(body.subspan(split));
        BOOST_TEST(done && done->status == cbor::parse_status::item_complete &&
                   done->consumed == body.size() - split);
        BOOST_TEST_EQ(reader->handler().consumer().accepted, events.size() + 1);
        BOOST_TEST(reader->finish().has_value());
    }
}

struct expected_error {
    cbor::errc code;
    stage layer;
    std::optional<std::size_t> offset{};
    std::optional<std::size_t> item{};
    bool truncated{};

    expected_error(cbor::errc value, stage source, std::optional<std::size_t> position = {},
                   std::optional<std::size_t> start = {}, bool partial = false)
        : code(value), layer(source), offset(position), item(start), truncated(partial) {}
};

template <typename Traits>
void failure(cbor::basic_cursor<Traits>& cursor, expected_error const& expected,
             std::initializer_list<cbor::path_component> components = {}) {
    for (int attempt = 0; attempt != 2; ++attempt) {
        auto const next = cursor.next();
        if (!BOOST_TEST(next.has_error())) {
            return;
        }
        auto const& error = next.error();
        BOOST_TEST(error.code == expected.code);
        BOOST_TEST(error.stage == expected.layer);
        BOOST_TEST(error.offset == expected.offset);
        BOOST_TEST(error.item_offset == expected.item);
        BOOST_TEST_EQ(error.path_truncated, expected.truncated);
        if (!BOOST_TEST_EQ(error.path_size, components.size())) {
            return;
        }
        std::size_t index = 0;
        for (auto const& component : components) {
            BOOST_TEST(error.path[index].kind == component.kind);
            BOOST_TEST_EQ(error.path[index].index, component.index);
            ++index;
        }
    }
}

void sequence_work_belongs_to_the_traversal() {
    // One scalar plus eleven heads including tags and encoded chunks.
    // Break bytes, synthesized ends and document boundaries consume no item credits.
    cbor::bytes_cursor cursor(message, {.max_items = 10}, mode::sequence);
    if (!first_root(cursor) || !pull(cursor, 0, 19)) {
        return;
    }
    failure(cursor, {cbor::errc::size_limit, stage::resource, 22, 20},
            {{.kind = path::array_element, .index = 2}});

    cursor.reset(cbor::bytes_view(message).first(origin));
    if (first_root(cursor)) {
        normal_end(cursor);
    }
    cursor.reset(message, {.max_items = 1}, mode::sequence);
    if (first_root(cursor) && accept(cursor, {kind::document_begin})) {
        failure(cursor, {cbor::errc::size_limit, stage::resource, origin, origin});
    }
    cursor.reset(message, {.max_items = 11}, mode::sequence);
    if (first_root(cursor) && pull(cursor, 0, 20)) {
        failure(cursor, {cbor::errc::size_limit, stage::resource, 24, 24},
                {{.kind = path::array_element, .index = 3}});
    }
    cursor.reset(message, {.max_items = 12}, mode::sequence);
    if (first_root(cursor) && pull(cursor, 0, events.size())) {
        normal_end(cursor);
    }
}

void options_precede_framing() {
    // Invalid policy on an empty sequence is still a configuration failure.
    cbor::bytes_cursor cursor(cbor::bytes_view{},
                              {.max_depth = cbor::default_traits::max_depth + 1}, mode::sequence);
    failure(cursor, {cbor::errc::invalid_options, stage::resource});
    cursor.reset(message);
    failure(cursor, {cbor::errc::invalid_options, stage::resource});
    cursor.reset(message, {.max_input_bytes = message.size() - 1}, mode::sequence);
    failure(cursor, {cbor::errc::size_limit, stage::resource, 0, 0});
    cursor.reset({}, {.max_items = 0}, mode::sequence);
    normal_end(cursor);
    cursor.reset({}, cbor::read_options(), mode::single);
    if (accept(cursor, {kind::document_begin})) {
        failure(cursor, {cbor::errc::unexpected_eof, stage::syntax, 0, 0});
    }
}

constexpr auto malformed = std::to_array<std::uint8_t>({
    0x18,
    42,
    0x82,
    0,
    0xa2,
    0,
    1,
    2,
    0x7f,
    0x61,
    'x',
    0x62,
    0xc3,
    0x28,
    0xff,
});

template <typename Traits>
bool before_chunk(cbor::basic_cursor<Traits>& cursor) {
    return first_root(cursor) && accept(cursor, {
                                                    kind::document_begin,
                                                    kind::begin_array,
                                                    kind::unsigned_integer,
                                                    kind::begin_map,
                                                    kind::unsigned_integer,
                                                    kind::unsigned_integer,
                                                    kind::unsigned_integer,
                                                    kind::begin_text,
                                                    kind::begin_text_chunk,
                                                    kind::text_part,
                                                    kind::end_text_chunk,
                                                });
}

struct short_path : cbor::default_traits {
    static constexpr std::size_t diagnostic_path_capacity = 2;
};

void a_tag_starts_the_item_even_if_its_head_never_completes() {
    // Root 2 is an array containing a map. The final tagged value is missing
    // the low byte of its two-byte integer argument.
    constexpr auto input = std::to_array<std::uint8_t>({0x18, 42, 0x81, 0xa1, 1, 0xc1, 0x19, 0});
    cbor::bytes_cursor cursor(input, cbor::read_options(), mode::sequence);
    if (first_root(cursor) && accept(cursor, {
                                                 kind::document_begin,
                                                 kind::begin_array,
                                                 kind::begin_map,
                                                 kind::unsigned_integer,
                                                 kind::tag,
                                             })) {
        failure(cursor, {cbor::errc::unexpected_eof, stage::syntax, 8, 5},
                {{.kind = path::array_element, .index = 0}, {.kind = path::map_value, .index = 0}});
    }
    cursor.reset(input, {.max_depth = 1}, mode::sequence);
    if (first_root(cursor) && accept(cursor, {kind::document_begin, kind::begin_array})) {
        failure(cursor, {cbor::errc::depth_limit, stage::resource, 3, 3},
                {{.kind = path::array_element, .index = 0}});
    }
}

void nested_failures_start_after_the_first_root() {
    // The second chunk of map value 1 lies inside array element 1.
    // A malformed continuation fails before delivery. A truncated payload first
    // publishes its provisional fragment and reports EOF on the next step.
    cbor::bytes_cursor cursor(malformed, cbor::read_options(), mode::sequence);
    auto const location = {
        cbor::path_component{.kind = path::array_element, .index = 1},
        cbor::path_component{.kind = path::map_value, .index = 1},
        cbor::path_component{.kind = path::string_chunk, .index = 1},
    };
    if (before_chunk(cursor) && accept(cursor, {kind::begin_text_chunk})) {
        failure(cursor, {cbor::errc::invalid_utf8, stage::text, 13, 11}, location);
    }
    cursor.reset(cbor::bytes_view(malformed).first(13));
    if (before_chunk(cursor) && accept(cursor, {kind::begin_text_chunk, kind::text_part})) {
        failure(cursor, {cbor::errc::unexpected_eof, stage::syntax, 13, 11}, location);
    }
    cursor.reset(malformed, {.max_string_bytes = 2}, mode::sequence);
    if (before_chunk(cursor)) {
        failure(cursor, {cbor::errc::size_limit, stage::resource, 11, 11}, location);
    }
    cbor::basic_cursor<short_path> compact(malformed, cbor::read_options(), mode::sequence);
    if (before_chunk(compact) && accept(compact, {kind::begin_text_chunk})) {
        failure(compact, {cbor::errc::invalid_utf8, stage::text, 13, 11, true},
                {{.kind = path::array_element, .index = 1}, {.kind = path::map_value, .index = 1}});
    }
}

}  // namespace

int main() {
    pause_at_each_boundary();
    copies_keep_independent_state();
    moves_preserve_open_frames();
    sequence_work_belongs_to_the_traversal();
    options_precede_framing();
    a_tag_starts_the_item_even_if_its_head_never_completes();
    nested_failures_start_after_the_first_root();
    return boost::report_errors();
}
