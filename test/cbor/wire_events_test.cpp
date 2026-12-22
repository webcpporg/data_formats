// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The generic event mapping of CBOR: the push handler at every split point,
// stop and resume, skipping and located visitor failures; the pull cursor
// with wire::drive; typed parsing without an index; and the event writer
// for wire::forward with its documented refusals.

#include <webcpp/data_formats/cbor/adapters/wire.hpp>

#include "wire_model.hpp"

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;
namespace wire = webcpp::wire;
using boost::system::error_code;
using wire_test::hex;

static_assert(wire::event_cursor<cbor::adapters::wire_cursor>);
// Every constructor reports a priming failure through an error code.
static_assert(!std::is_constructible_v<cbor::adapters::wire_cursor, cbor::bytes_view>);

namespace {

/** Every CBOR construct with a generic model, including an indefinite string. */
constexpr std::string_view fixture =
    "a9 01 63 6f 6e 65"                                             // 1: "one"
    " 61 61 7f 62 68 65 63 6c 6c 6f ff"                             // "a": (_ "he", "llo")
    " 20 c2 42 01 00"                                               // -1: 2(h'0100')
    " 61 66 83 f9 3c 00 fa 3f c0 00 00 fb 40 09 21 fb 54 44 2d 18"  // "f": [1.0, 1.5, pi]
    " 61 73 9f f0 f7 f6 f5 f8 ff ff"  // "s": [_ simple(16), undefined, null, true, simple(255)]
    " 41 00 60"                       // h'00': ""
    " 5f ff 40"                       // (_ ): h''
    " a0 80"                          // {}: []
    " f4 c1 1a 51 4b 67 b0";          // false: 1(1363896240)

/** The same constructs with shortest arguments and no indefinite string. */
constexpr std::string_view canonical =
    "a8 01 63 6f 6e 65"
    " 61 61 65 68 65 6c 6c 6f"
    " 20 c2 42 01 00"
    " 61 66 83 f9 3c 00 fa 3f c0 00 00 fb 40 09 21 fb 54 44 2d 18"
    " 61 73 9f f0 f7 f6 f5 f8 ff ff"
    " 41 00 60"
    " a0 bf 01 02 ff"
    " f4 c1 1a 51 4b 67 b0";

std::string describe(wire::event const& e) {
    std::string out = std::to_string(static_cast<int>(e.kind));
    out += ':' + std::to_string(static_cast<int>(e.where)) + ':' + std::to_string(e.depth);
    out += e.partial ? ":p" : ":f";
    out += e.negative ? ":-" : ":+";
    out += ':' + std::to_string(e.width) + ':' + std::to_string(e.subtype) + ':' +
           std::to_string(e.argument);
    out += e.count ? ':' + std::to_string(*e.count) : std::string(":_");
    out += ":[" + std::string(wire::as_text(e.data)) + "]@" + std::to_string(e.offset);
    return out;
}

/** Records every event; can stop after each one or fail on one. */
struct recorder {
    std::vector<wire::event> events{};
    std::vector<std::vector<std::byte>> payloads{};
    bool stop_each{};
    std::optional<std::size_t> fail_at{};
    std::optional<std::uint64_t> skip_count{};

    wire::flow operator()(wire::event const& e, error_code& ec) {
        if (fail_at && events.size() == *fail_at) {
            ec = wire::errc::stopped;
            return wire::flow::next;
        }
        events.push_back(e);
        // Copy the payload: it expires when the callback returns.
        payloads.emplace_back(e.data.begin(), e.data.end());
        events.back().data = {};
        if (skip_count && e.kind == wire::event_kind::begin_array && e.count == *skip_count) {
            return wire::flow::skip;
        }
        return stop_each ? wire::flow::stop : wire::flow::next;
    }

    /** Descriptions with payloads restored. */
    [[nodiscard]] std::vector<std::string> trace() const {
        std::vector<std::string> out;
        for (std::size_t i = 0; i < events.size(); ++i) {
            auto e = events[i];
            e.data = payloads[i];
            out.push_back(describe(e));
        }
        return out;
    }

    /** Descriptions after joining string fragments, without offsets. */
    [[nodiscard]] std::vector<std::string> logical() const {
        std::vector<std::string> out;
        std::vector<std::byte> joined;
        for (std::size_t i = 0; i < events.size(); ++i) {
            auto e = events[i];
            if (e.kind == wire::event_kind::text || e.kind == wire::event_kind::bytes) {
                joined.insert(joined.end(), payloads[i].begin(), payloads[i].end());
                if (e.partial) {
                    continue;
                }
                e.data = joined;
            } else {
                e.data = payloads[i];
            }
            e.offset = 0;
            out.push_back(describe(e));
            joined.clear();
        }
        return out;
    }
};

std::vector<std::string> cursor_trace(std::vector<std::uint8_t> const& input) {
    error_code ec;
    cbor::adapters::wire_cursor cursor(cbor::bytes_view(input), ec);
    BOOST_TEST(!ec);
    recorder out;
    auto const status = wire::drive(cursor, out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(status == wire::drive_status::completed);
    return out.trace();
}

/** A parser that drives a borrowed visitor. */
template <class Visitor>
cbor::adapters::wire_parser<Visitor&> parser_for(Visitor& visitor) {
    return cbor::adapters::wire_parser<Visitor&>(cbor::adapters::wire_handler<Visitor&>(visitor));
}

/** Push input in the given pieces, resuming after every stop, and finish. */
template <class Visitor>
cbor::result<void> push(cbor::adapters::wire_parser<Visitor&>& parser,
                        std::vector<std::uint8_t> const& input,
                        std::vector<std::size_t> const& cuts, std::size_t& stops) {
    std::size_t at = 0;
    std::size_t piece = 0;
    for (;;) {
        auto const end = piece < cuts.size() ? cuts[piece] : input.size();
        auto const progress = parser.write_some(cbor::bytes_view(input).subspan(at, end - at));
        if (!progress) {
            return progress.error();
        }
        at += progress->consumed;
        if (progress->status == cbor::parse_status::item_complete) {
            BOOST_TEST_EQ(at, input.size());
            return parser.finish();
        }
        if (progress->status == cbor::parse_status::stopped) {
            ++stops;
            continue;
        }
        BOOST_TEST_EQ(at, end);
        if (piece < cuts.size()) {
            ++piece;
        } else {
            return parser.finish();
        }
    }
}

void handler_matches_cursor() {
    auto const input = hex(fixture);
    auto const pulled = cursor_trace(input);
    BOOST_TEST_EQ(pulled.size(), 38U);
    recorder whole;
    auto parser = parser_for(whole);
    std::size_t stops = 0;
    BOOST_TEST(push(parser, input, {}, stops).has_value());
    // One write delivers the same events, offsets included, as the cursor.
    BOOST_TEST(whole.trace() == pulled);
    auto const logical = whole.logical();
    // Every two-way split, and stops after every event, deliver the same
    // logical events exactly once.
    for (std::size_t k = 0; k <= input.size(); ++k) {
        for (bool const stop_each : {false, true}) {
            recorder split{.stop_each = stop_each};
            auto p = parser_for(split);
            std::size_t split_stops = 0;
            BOOST_TEST(push(p, input, {k}, split_stops).has_value());
            BOOST_TEST(split.logical() == logical);
            if (stop_each) {
                BOOST_TEST_EQ(split_stops, split.events.size());
            }
        }
    }
    // One byte at a time.
    std::vector<std::size_t> every;
    for (std::size_t k = 1; k < input.size(); ++k) {
        every.push_back(k);
    }
    recorder bytewise{.stop_each = true};
    auto p = parser_for(bytewise);
    std::size_t bytewise_stops = 0;
    BOOST_TEST(push(p, input, every, bytewise_stops).has_value());
    BOOST_TEST(bytewise.logical() == logical);
    BOOST_TEST_EQ(bytewise_stops, bytewise.events.size());
}

recorder pulled_events(std::vector<std::uint8_t> const& input) {
    error_code ec;
    cbor::adapters::wire_cursor cursor(cbor::bytes_view(input), ec);
    recorder out;
    wire::drive(cursor, out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(out.events.size(), 38U);
    return out;
}

void scalar_events() {
    auto const out = pulled_events(hex(fixture));
    auto const& e = out.events;
    using enum wire::event_kind;
    BOOST_TEST(e[0].kind == begin_map && e[0].count == 9U && e[0].where == wire::position::root);
    BOOST_TEST(e[1].kind == integer && e[1].where == wire::position::key && e[1].depth == 1U);
    BOOST_TEST(e[8].kind == integer && e[8].negative && e[8].argument == 0U);
    BOOST_TEST(e[9].kind == tag && e[9].argument == 2U && e[9].where == wire::position::value);
    // Floats keep their width and raw bits.
    BOOST_TEST(e[13].kind == floating && e[13].width == 16U && e[13].argument == 0x3c00U);
    BOOST_TEST_EQ(e[13].number, 1.0);
    BOOST_TEST(e[14].width == 32U && e[14].argument == 0x3fc00000U && e[14].number == 1.5);
    BOOST_TEST(e[15].width == 64U && e[15].argument == 0x400921fb54442d18ULL);
    BOOST_TEST(e[15].where == wire::position::element && e[15].depth == 2U);
    // Simple values are native events with their exact encoding.
    BOOST_TEST(e[19].kind == native && e[19].subtype == cbor::adapters::simple_value_subtype);
    BOOST_TEST(e[19].argument == 16U &&
               out.payloads[19] == std::vector<std::byte>{std::byte{0xf0}});
    BOOST_TEST(e[20].kind == undefined && e[21].kind == null && e[22].kind == boolean);
    BOOST_TEST(e[23].kind == native && e[23].argument == 255U);
    BOOST_TEST((out.payloads[23] == std::vector<std::byte>{std::byte{0xf8}, std::byte{0xff}}));
}

void string_events() {
    auto const out = pulled_events(hex(fixture));
    auto const& e = out.events;
    using enum wire::event_kind;
    // The indefinite text: an empty partial event at its header, two partial
    // fragments and a final empty event at its break.
    BOOST_TEST(e[4].kind == text && e[4].partial && !e[4].count && e[4].offset == 8U);
    BOOST_TEST(out.payloads[4].empty() && e[4].where == wire::position::value);
    BOOST_TEST(e[5].kind == text && e[5].partial && !e[5].count && e[5].offset == 10U);
    BOOST_TEST(e[6].kind == text && e[6].partial && e[6].offset == 13U);
    BOOST_TEST(e[7].kind == text && !e[7].partial && out.payloads[7].empty());
    BOOST_TEST_EQ(e[7].offset, 16U);
    BOOST_TEST(e[10].kind == bytes && e[10].count == 2U && e[10].where == wire::position::value);
    // Empty strings: a definite one is one final event, an indefinite one a
    // partial and a final event.
    BOOST_TEST(e[26].kind == text && !e[26].partial && e[26].count == 0U && e[26].offset == 54U);
    BOOST_TEST(e[27].kind == bytes && e[27].partial && e[27].offset == 55U);
    BOOST_TEST(e[28].kind == bytes && !e[28].partial && !e[28].count && e[28].offset == 56U);
    BOOST_TEST(e[27].where == wire::position::key && e[28].where == wire::position::key);
}

void container_events() {
    auto const out = pulled_events(hex(fixture));
    auto const& e = out.events;
    using enum wire::event_kind;
    BOOST_TEST(e[16].kind == end_array && e[16].where == wire::position::value);
    BOOST_TEST(e[18].kind == begin_array && !e[18].count);
    BOOST_TEST(e[29].kind == bytes && e[29].count == 0U && e[29].where == wire::position::value);
    BOOST_TEST(e[30].kind == begin_map && e[30].count == 0U && e[31].kind == end_map);
    BOOST_TEST(e[30].where == wire::position::key && e[31].where == wire::position::key);
    BOOST_TEST(e[37].kind == end_map && e[37].where == wire::position::root);
}

void skipping() {
    auto const input = hex(fixture);
    // Skip the float array, the only array of three elements, in one write.
    recorder skipped{.skip_count = 3};
    auto whole = parser_for(skipped);
    std::size_t whole_stops = 0;
    BOOST_TEST(push(whole, input, {}, whole_stops).has_value());
    auto const& e = skipped.events;
    BOOST_TEST_EQ(e.size(), 38U - 4U);
    BOOST_TEST(e[12].kind == wire::event_kind::begin_array);
    BOOST_TEST(e[13].kind == wire::event_kind::text);
    BOOST_TEST(e[13].where == wire::position::key && e[13].depth == 1U);
    BOOST_TEST_EQ(skipped.payloads[13].size(), 1U);
    // The same logical events at every split, with stops after each event.
    for (std::size_t k = 0; k <= input.size(); ++k) {
        recorder skipping{.stop_each = true, .skip_count = 3};
        auto p = parser_for(skipping);
        std::size_t stops = 0;
        BOOST_TEST(push(p, input, {k}, stops).has_value());
        BOOST_TEST(skipping.logical() == skipped.logical());
    }
    // The same skip through the cursor and wire::drive.
    error_code ec;
    cbor::adapters::wire_cursor cursor(cbor::bytes_view(input), ec);
    recorder pulled{.skip_count = 3};
    BOOST_TEST(wire::drive(cursor, pulled, ec) == wire::drive_status::completed);
    BOOST_TEST_EQ(pulled.events.size(), 38U - 4U);
}

/** Push the fixture into a visitor that fails on one event; the diagnostic. */
std::optional<cbor::diagnostic> failure_at(std::size_t index) {
    auto const input = hex(fixture);
    recorder failing{.fail_at = index};
    auto p = parser_for(failing);
    std::size_t stops = 0;
    auto const result = push(p, input, {}, stops);
    if (result) {
        return std::nullopt;
    }
    // The failure is the parser's sticky diagnostic.
    BOOST_TEST(!p.write_some(cbor::bytes_view(input)).has_value());
    return result.error();
}

void located_failures() {
    // A visitor failure on the binary32 float is located: offset 28, path
    // map_value[3] then array_element[1].
    auto const d = failure_at(14);
    BOOST_TEST(d.has_value());
    BOOST_TEST(d && d->code == wire::errc::stopped);
    BOOST_TEST(d && d->stage == cbor::error_stage::conversion);
    BOOST_TEST(d && d->offset == 28U && d->item_offset == 28U);
    BOOST_TEST(d && d->path_size == 2U);
    BOOST_TEST(d && d->path[0].kind == cbor::path_kind::map_value && d->path[0].index == 3U);
    BOOST_TEST(d && d->path[1].kind == cbor::path_kind::array_element && d->path[1].index == 1U);
    // Inside an indefinite string the path names the chunk.
    auto const chunk = failure_at(6);
    BOOST_TEST(chunk && chunk->offset == 13U && chunk->item_offset == 12U);
    BOOST_TEST(chunk && chunk->path_size == 2U);
    BOOST_TEST(chunk && chunk->path[0].kind == cbor::path_kind::map_value);
    BOOST_TEST(chunk && chunk->path[0].index == 1U);
    BOOST_TEST(chunk && chunk->path[1].kind == cbor::path_kind::string_chunk);
    BOOST_TEST(chunk && chunk->path[1].index == 1U);
    // The visitor sees the empty string head or the break, even though
    // the native end callback points just past the encoding.
    auto const empty = failure_at(26);
    BOOST_TEST(empty && empty->offset == 54U && empty->item_offset == 54U);
    BOOST_TEST(empty && empty->path_size == 1U &&
               empty->path[0].kind == cbor::path_kind::map_value && empty->path[0].index == 5U);
    auto const text_end = failure_at(7);
    BOOST_TEST(text_end && text_end->offset == 16U && text_end->item_offset == 8U);
    auto const bytes_end = failure_at(28);
    BOOST_TEST(bytes_end && bytes_end->offset == 56U && bytes_end->item_offset == 55U);
    BOOST_TEST(bytes_end && bytes_end->path_size == 1U &&
               bytes_end->path[0].kind == cbor::path_kind::map_key &&
               bytes_end->path[0].index == 6U);
}

/** The manifest with chunked strings and an indefinite map. */
constexpr std::string_view chunked_manifest =
    "a2 65 66 69 6c 65 73 82"
    " a2 64 6e 61 6d 65 7f 62 64 65 62 6d 6f ff 66 6c 65 6e 67 74 68 18 2a"
    " a2 7f 61 6e 63 61 6d 65 ff 61 78 66 6c 65 6e 67 74 68 07"
    " 64 74 61 67 73 bf 61 6b 61 76 ff";

void typed_parsing_at_every_split() {
    auto const expected = wire_test::sample_manifest();
    for (auto const text : {wire_test::manifest_deterministic, chunked_manifest}) {
        auto const input = hex(text);
        for (std::size_t k = 0; k <= input.size(); ++k) {
            model::manifest out{};
            cbor::adapters::typed_reader<model::manifest> reader(out);
            auto p = parser_for(reader);
            std::size_t stops = 0;
            BOOST_TEST(push(p, input, {k}, stops).has_value());
            // The reader stops the parser once, after the root's last event.
            BOOST_TEST_EQ(stops, 1U);
            BOOST_TEST(reader.done());
            BOOST_TEST(out == expected);
        }
    }
}

template <class T>
cbor::result<void> parse_typed(std::vector<std::uint8_t> const& input) {
    T out{};
    return cbor::adapters::detail::parse_typed<cbor::default_traits>(out, cbor::bytes_view(input),
                                                                     {}, {});
}

void typed_parsing_failures() {
    // A mapping failure carries the byte offset of the rejected key.
    auto const failed = parse_typed<model::file_entry>(hex("a2 64 6e 61 6d 65 61 61 61 78 01"));
    BOOST_TEST(!failed && failed.error().code == wire::errc::unknown_field);
    BOOST_TEST(!failed && failed.error().offset == 9U && failed.error().item_offset == 8U);
    BOOST_TEST(!failed && failed.error().path_size == 1U);
    BOOST_TEST(!failed && failed.error().path[0].kind == cbor::path_kind::map_key);
    BOOST_TEST(!failed && failed.error().path[0].index == 1U);
    // Trailing bytes after the root.
    auto trailing = hex(wire_test::manifest_deterministic);
    trailing.push_back(0);
    auto const extra = parse_typed<model::manifest>(trailing);
    BOOST_TEST(!extra && extra.error().code == cbor::errc::trailing_data);
    BOOST_TEST(!extra && extra.error().offset == trailing.size() - 1);
    // Truncation.
    auto truncated = hex(wire_test::manifest_deterministic);
    truncated.pop_back();
    auto const eof = parse_typed<model::manifest>(truncated);
    BOOST_TEST(!eof && eof.error().code == cbor::errc::unexpected_eof);
}

void cursor_stepping() {
    error_code ec;
    // Priming, next, done.
    auto const two = hex("82 01 02");
    cbor::adapters::wire_cursor cursor(cbor::bytes_view(two), ec);
    BOOST_TEST(!ec && !cursor.done());
    BOOST_TEST(cursor.current().kind == wire::event_kind::begin_array);
    cursor.next(ec);
    BOOST_TEST(cursor.current().kind == wire::event_kind::integer);
    BOOST_TEST_EQ(cursor.current().argument, 1U);
    // skip on a scalar consumes it alone.
    cursor.skip(ec);
    BOOST_TEST_EQ(cursor.current().argument, 2U);
    cursor.next(ec);
    cursor.next(ec);
    BOOST_TEST(!ec && cursor.done());
    cursor.next(ec);
    BOOST_TEST(!ec && cursor.done());
    // skip on a tag consumes the tagged container.
    auto const nested = hex("82 c1 82 01 02 03");
    cursor.reset(cbor::bytes_view(nested), ec);
    BOOST_TEST(!ec && !cursor.done());
    cursor.next(ec);
    BOOST_TEST(cursor.current().kind == wire::event_kind::tag);
    cursor.skip(ec);
    BOOST_TEST(cursor.current().kind == wire::event_kind::integer);
    BOOST_TEST_EQ(cursor.current().argument, 3U);
}

void cursor_failures() {
    error_code ec;
    // A sticky failure with its diagnostic.
    auto const truncated = hex("82 01 19 01");
    cbor::adapters::wire_cursor broken(cbor::bytes_view(truncated), ec);
    BOOST_TEST(!ec);
    broken.next(ec);
    broken.next(ec);
    BOOST_TEST(ec == cbor::errc::unexpected_eof);
    BOOST_TEST(broken.done());
    BOOST_TEST(broken.diagnostic().has_value() && broken.diagnostic()->offset == 4U);
    ec.clear();
    broken.next(ec);
    BOOST_TEST(ec == cbor::errc::unexpected_eof);
    broken.skip(ec);
    BOOST_TEST(ec == cbor::errc::unexpected_eof);
    // Empty input: a priming failure in single mode, an empty sequence otherwise.
    std::vector<std::uint8_t> const empty;
    cbor::adapters::wire_cursor const none(cbor::bytes_view(empty), ec);
    BOOST_TEST(ec == cbor::errc::unexpected_eof && none.done());
    BOOST_TEST(none.error() == cbor::errc::unexpected_eof);
    cbor::read_options const defaults;
    cbor::adapters::wire_cursor no_roots(cbor::bytes_view(empty), ec, defaults,
                                         cbor::cursor_mode::sequence);
    BOOST_TEST(!ec && no_roots.done());
    // reset reports a priming failure the same way, and a later reset clears it.
    auto const reserved = hex("1c");
    no_roots.reset(cbor::bytes_view(reserved), ec);
    BOOST_TEST(ec == cbor::errc::reserved_additional_info && no_roots.done());
    recorder events;
    ec.clear();
    BOOST_TEST(wire::drive(no_roots, events, ec) == wire::drive_status::failed);
    BOOST_TEST(ec == cbor::errc::reserved_additional_info);
    BOOST_TEST(events.events.empty());
    auto const one = hex("01");
    no_roots.reset(cbor::bytes_view(one), ec);
    BOOST_TEST(!ec && !no_roots.done());
}

void cursor_copies() {
    // A copied cursor keeps a valid current event after its source is gone:
    // a simple value's encoding lives in static storage.
    auto const input = hex("82 f0 f8 ff");
    error_code ec;
    std::optional<cbor::adapters::wire_cursor> source(std::in_place, cbor::bytes_view(input), ec);
    source->next(ec);
    auto const copy = *source;
    source.reset();
    BOOST_TEST(copy.current().kind == wire::event_kind::native);
    BOOST_TEST(copy.current().data.size() == 1U &&
               std::to_integer<unsigned>(copy.current().data[0]) == 0xf0U);
}

void cursor_framing() {
    error_code ec;
    // Single framing rejects trailing data; a sequence yields each root.
    auto const roots = hex("01 02");
    cbor::adapters::wire_cursor single(cbor::bytes_view(roots), ec);
    BOOST_TEST_EQ(single.current().argument, 1U);
    single.next(ec);
    BOOST_TEST(ec == cbor::errc::trailing_data);
    cbor::read_options const defaults;
    cbor::adapters::wire_cursor sequence(cbor::bytes_view(roots), ec, defaults,
                                         cbor::cursor_mode::sequence);
    recorder out;
    BOOST_TEST(wire::drive(sequence, out, ec) == wire::drive_status::completed);
    BOOST_TEST_EQ(out.events.size(), 2U);
    BOOST_TEST(out.events[1].where == wire::position::root && out.events[1].offset == 1U);
}

/** Print map keys as their kinds dictate; an integer stays an integer. */
struct key_printer {
    std::string out{};

    wire::flow operator()(wire::event const& e, error_code& /*ec*/) {
        if (e.where != wire::position::key) {
            return wire::flow::next;
        }
        if (!out.empty()) {
            out += ' ';
        }
        switch (e.kind) {
            case wire::event_kind::integer:
                out +=
                    e.negative ? "-" + std::to_string(e.argument + 1) : std::to_string(e.argument);
                break;
            case wire::event_kind::text:
                out += '"' + std::string(wire::as_text(e.data)) + '"';
                break;
            case wire::event_kind::bytes: out += "h'" + std::to_string(e.data.size()) + "'"; break;
            default: out += '?';
        }
        return wire::flow::next;
    }
};

void key_printing_visitor() {
    // {1: "a", "b": 2, -3: h'00', h'01': 4}
    auto const input = hex("a4 01 61 61 61 62 02 22 41 00 41 01 04");
    error_code ec;
    cbor::adapters::wire_cursor cursor(cbor::bytes_view(input), ec);
    key_printer printer;
    BOOST_TEST(wire::drive(cursor, printer, ec) == wire::drive_status::completed);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(printer.out, "1 \"b\" -3 h'1'");
    // The same visitor pushed by the parser, one byte at a time.
    key_printer pushed;
    auto p = parser_for(pushed);
    for (std::size_t i = 0; i < input.size(); ++i) {
        auto const progress = p.write_some(cbor::bytes_view(input).subspan(i, 1));
        BOOST_TEST(progress.has_value() && progress->consumed == 1U);
    }
    BOOST_TEST(p.finish().has_value());
    BOOST_TEST_EQ(pushed.out, printer.out);
}

void typed_reader_over_cursor() {
    auto const input = hex(chunked_manifest);
    error_code ec;
    cbor::adapters::wire_cursor cursor(cbor::bytes_view(input), ec);
    model::manifest out{};
    cbor::adapters::typed_reader<model::manifest> reader(out);
    BOOST_TEST(wire::drive(cursor, reader, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec);
    BOOST_TEST(out == wire_test::sample_manifest());
    BOOST_TEST(cursor.done());
}

std::vector<std::uint8_t> forward(std::vector<std::uint8_t> const& input, error_code& ec,
                                  cbor::encoding_profile profile = {}) {
    std::vector<std::uint8_t> out((input.size() * 2) + 16);
    std::array<std::uint8_t, 256> keys{};
    cbor::bytes_encoder encoder(cbor::span_sink(cbor::writable_bytes(out)), {.profile = profile},
                                {.key_bytes = cbor::writable_bytes(keys)});
    cbor::adapters::event_writer<cbor::bytes_encoder> writer{encoder};
    wire::encoder_visitor<decltype(writer)> visitor{writer};
    cbor::adapters::wire_cursor cursor(cbor::bytes_view(input), ec);
    if (ec) {
        return {};
    }
    wire::drive(cursor, visitor, ec);
    if (ec) {
        return {};
    }
    auto const finished = encoder.finish();
    if (!finished) {
        ec = finished.error().code;
        return {};
    }
    out.resize(*finished);
    return out;
}

// A handler borrows input only during the callback. Reuse the input
// after each write and drain the queued output only after the entire root.
void queued_strings() {
    constexpr std::array<std::uint8_t, 9> input{
        0x84,              // Four items.
        0x62, 0xc3, 0xa9,  // Definite UTF-8 text.
        0x42, 0x00, 0xff,  // Binary octets.
        0x60, 0x40,        // Empty text and empty bytes.
    };
    for (bool const split : {false, true}) {
        wire::packet packet;
        cbor::basic_encoder encoder{cbor::adapters::basic_packet_sink<>{&packet}};
        cbor::adapters::event_writer writer{encoder};
        wire::encoder_visitor<decltype(writer)> visitor{writer};
        auto parser = parser_for(visitor);
        auto slot = input;
        auto const n = split ? 1U : input.size();
        for (std::size_t i = 0; i < input.size(); i += n) {
            slot.front() = input[i];
            auto const progress = parser.write_some(cbor::bytes_view(slot).first(n));
            BOOST_TEST(progress.has_value() && progress->consumed == n);
            slot.fill(0x21);
        }
        BOOST_TEST(parser.finish().has_value());
        auto const written = encoder.finish();
        BOOST_TEST(written.has_value() && *written == input.size());
        BOOST_TEST(encoder.done());
        std::array<std::uint8_t, input.size()> output{};
        BOOST_TEST_EQ(packet.copy_into(std::as_writable_bytes(std::span(output))), input.size());
        BOOST_TEST(packet.empty());
        BOOST_TEST(output == input);
    }
}

void lossless_forward() {
    error_code ec;
    for (auto const text : {canonical, wire_test::manifest_deterministic}) {
        auto const input = hex(text);
        BOOST_TEST(forward(input, ec) == input);
        BOOST_TEST(!ec);
    }
    // Deterministic input stays identical under a deterministic profile.
    auto const deterministic = hex(wire_test::manifest_deterministic);
    BOOST_TEST(forward(deterministic, ec, cbor::encoding_profile::rfc8949_core_deterministic) ==
               deterministic);
    // The shortest argument width changes at each of these boundaries.
    auto const boundaries = hex("85 17 18 18 19 01 00 1a 00 01 00 00 1b 00 00 00 01 00 00 00 00");
    BOOST_TEST(forward(boundaries, ec) == boundaries);
    BOOST_TEST(!ec);
}

void non_preferred_heads() {
    for (auto const* const text : {
             "18 05",                       // unsigned integer
             "39 00 ff",                    // negative integer
             "1a 00 00 ff ff",              // argument fits in two bytes
             "1b 00 00 00 00 ff ff ff ff",  // argument fits in four bytes
             "d8 01 00",                    // tag
             "98 01 01",                    // array length
             "b8 00",                       // map length
             "58 00",                       // empty bytes
             "78 00",                       // empty text
             "59 00 02 01 02",              // bytes
             "78 02 c3 a9",                 // text
         }) {
        auto const input = hex(text);
        error_code ec;
        cbor::adapters::wire_cursor cursor(cbor::bytes_view(input), ec);
        BOOST_TEST(!ec);
        if (!BOOST_TEST(!cursor.done())) {
            continue;
        }
        BOOST_TEST(cursor.current().non_preferred);
        std::array<std::uint8_t, 32> output{};
        cbor::bytes_encoder encoder{cbor::span_sink(cbor::writable_bytes(output))};
        cbor::adapters::event_writer<cbor::bytes_encoder> writer{encoder};
        wire::encoder_visitor<decltype(writer)> visitor{writer};
        wire::drive(cursor, visitor, ec);
        BOOST_TEST(ec == wire::errc::unsupported_value);
        BOOST_TEST_EQ(encoder.bytes_written(), 0U);

        // Native parsing accepts these values. Even a split head or a split
        // text payload must expose the loss before any fragment is written.
        for (std::size_t k = 0; k <= input.size(); ++k) {
            recorder events{.stop_each = true};
            auto parser = parser_for(events);
            std::size_t stops = 0;
            BOOST_TEST(push(parser, input, {k}, stops).has_value());
            if (BOOST_TEST(!events.events.empty())) {
                BOOST_TEST(events.events.front().non_preferred);
                for (auto const& e : events.events) {
                    if (e.kind == wire::event_kind::text || e.kind == wire::event_kind::bytes) {
                        BOOST_TEST(e.non_preferred);
                    }
                }
            }
        }
    }
    // The tag's width and the tagged value's width are independent.
    error_code ec;
    BOOST_TEST(forward(hex("c1 18 05"), ec).empty());
    BOOST_TEST(ec == wire::errc::unsupported_value);
}

void exact_floating_heads() {
    error_code ec;
    for (auto const* const text : {"fa 3f c0 00 00", "fb 80 00 00 00 00 00 00 00", "f9 7e 01"}) {
        auto const input = hex(text);
        // General encoding preserves the width and the NaN payload.
        BOOST_TEST(forward(input, ec) == input);
        BOOST_TEST(!ec);
        for (auto const profile : {
                 cbor::encoding_profile::rfc8949_core_deterministic,
                 cbor::encoding_profile::rfc8949_length_first,
             }) {
            BOOST_TEST(forward(input, ec, profile).empty());
            BOOST_TEST(ec == cbor::errc::unsupported_representation);
        }
    }
    auto const preferred = hex("82 f9 3e 00 f9 7e 00");
    BOOST_TEST(forward(preferred, ec, cbor::encoding_profile::rfc8949_core_deterministic) ==
               preferred);
    BOOST_TEST(!ec);
}

void refused_forward() {
    error_code ec;
    // An indefinite string arrives as partial fragments.
    forward(hex(fixture), ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    // Kinds CBOR does not write from events.
    std::array<std::uint8_t, 64> out{};
    cbor::bytes_encoder encoder{cbor::span_sink(cbor::writable_bytes(out))};
    cbor::adapters::event_writer<cbor::bytes_encoder> writer{encoder};
    wire::event decimal{};
    decimal.kind = wire::event_kind::decimal;
    decimal.data = wire::as_bytes("18446744073709551616");
    ec.clear();
    wire::forward(decimal, writer, ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    wire::event extension{};
    extension.kind = wire::event_kind::extension;
    ec.clear();
    wire::forward(extension, writer, ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    wire::event odd{};
    odd.kind = wire::event_kind::floating;
    odd.width = 80;
    ec.clear();
    wire::forward(odd, writer, ec);
    BOOST_TEST(ec == cbor::errc::unsupported_representation);
    wire::event other{};
    other.kind = wire::event_kind::native;
    other.subtype = 99;
    ec.clear();
    wire::forward(other, writer, ec);
    BOOST_TEST(ec == cbor::errc::unsupported_representation);
    // Nothing was written for any refusal.
    BOOST_TEST_EQ(encoder.bytes_written(), 0U);
    // The encoder still checks the sequence: a second root is refused.
    BOOST_TEST(wire::forward(wire::make_integer(1), writer, ec) == wire::flow::next);
    ec.clear();
    wire::forward(wire::make_integer(2), writer, ec);
    BOOST_TEST(ec == cbor::errc::invalid_state);
}

}  // namespace

int main() {
    handler_matches_cursor();
    scalar_events();
    string_events();
    container_events();
    skipping();
    located_failures();
    typed_parsing_at_every_split();
    typed_parsing_failures();
    cursor_stepping();
    cursor_failures();
    cursor_copies();
    cursor_framing();
    key_printing_visitor();
    typed_reader_over_cursor();
    queued_strings();
    lossless_forward();
    non_preferred_heads();
    exact_floating_heads();
    refused_forward();
    return boost::report_errors();
}
