// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The generic event mapping and the bridge (brief 2.5 and 4.8): native events
// mapped to webcpp::wire::event with full information; the push parser driving
// a Wire visitor, with pause, skip and failure; rows rebuilt from the events
// of both the push parser and the cursor; forwarding cursor events into the
// encoder reproduces canonical input, and lossy forwards are refused.

#include <webcpp/data_formats/csv.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace wire = webcpp::wire;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {

constexpr auto f1 = "a,\"b,b\",\"c\"\"d\"\r\n"sv;

/** Record every generic event as text: kind, depth, where, fragment flag, data, offset. */
struct recorder {
    std::vector<std::string> log;
    std::size_t stop_after = static_cast<std::size_t>(-1);
    bool skip_rows{};
    bool fail_on_text{};

    wire::flow operator()(wire::event const& e, error_code& ec) {
        std::string line;
        switch (e.kind) {
            case wire::event_kind::begin_array: line = "["; break;
            case wire::event_kind::end_array: line = "]"; break;
            case wire::event_kind::text: line = e.partial ? "~" : "t"; break;
            default: line = "?"; break;
        }
        line += std::to_string(e.depth);
        line += e.where == wire::position::root ? "r" : "e";
        if (e.kind == wire::event_kind::text) {
            line += ":" + std::string(wire::as_text(e.data));
            if (e.count) {
                line += "#" + std::to_string(*e.count);
            }
        }
        line += "@" + std::to_string(e.offset);
        log.push_back(line);
        if (fail_on_text && e.kind == wire::event_kind::text) {
            ec = csv::errc::handler_error;
        }
        if (skip_rows && e.kind == wire::event_kind::begin_array && e.depth == 1) {
            return wire::flow::skip;
        }
        return log.size() == stop_after ? wire::flow::stop : wire::flow::next;
    }
};

void event_mapping() {
    // The push parser maps every native event with its coordinates.
    recorder r;
    csv::adapters::wire_parser<recorder&> p(csv::parse_options(), r);
    error_code ec;
    p.write_some(false, f1, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    std::vector<std::string> const want{
        "[0r@0", "[1e@0", "t2e:a#1@0", "t2e:b,b#3@2", "~2e:c@9", "t2e:\"d#3@8", "]1e@0", "]0r@16",
    };
    BOOST_TEST(r.log == want);
    if (r.log != want) {
        for (auto const& l : r.log) {
            std::cerr << l << '\n';
        }
    }
    // Rows framing: every row is a root.
    recorder rows;
    csv::adapters::wire_parser<recorder&> q(csv::parse_options(), rows, csv::framing::rows);
    q.write_some(false, "x\r\ny"sv, ec);
    std::vector<std::string> const rooted{
        "[0r@0", "t1e:x#1@0", "]0r@0", "[0r@3", "t1e:y#1@3", "]0r@3",
    };
    BOOST_TEST(rows.log == rooted);
    // The mapping function itself.
    csv::event n{};
    n.kind = csv::event_kind::field_part;
    n.data = "ab";
    n.offset = 7;
    auto const g = csv::adapters::to_wire(n);
    BOOST_TEST(g.kind == wire::event_kind::text);
    BOOST_TEST(g.partial);
    BOOST_TEST(!g.count);
    BOOST_TEST_EQ(g.depth, 2U);
    BOOST_TEST_EQ(g.offset, 7U);
}

void pause_skip_and_failure() {
    // flow::stop pauses the parser right after the event; resuming repeats nothing.
    recorder r;
    r.stop_after = 3;
    csv::adapters::wire_parser<recorder&> p(csv::parse_options(), r);
    error_code ec;
    std::string_view rest = f1;
    std::size_t writes = 0;
    while (!p.done() && !ec) {
        auto const n = p.write_some(false, rest, ec);
        rest.remove_prefix(n);
        ++writes;
        r.stop_after += 3;
    }
    BOOST_TEST(!ec);
    BOOST_TEST_GT(writes, 1U);
    BOOST_TEST_EQ(r.log.size(), 8U);
    // flow::skip on a row consumes it without delivery.
    recorder s;
    s.skip_rows = true;
    csv::adapters::wire_parser<recorder&> q(csv::parse_options(), s);
    q.write_some(false, "a,b\r\nc,d\r\n"sv, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(s.log.size(), 4U);
    // A visitor failure is the parser's sticky failure.
    recorder f;
    f.fail_on_text = true;
    csv::adapters::wire_parser<recorder&> b(csv::parse_options(), f);
    b.write_some(false, f1, ec);
    BOOST_TEST(ec == csv::errc::handler_error);
    b.write_some(false, f1, ec);
    BOOST_TEST(ec == csv::errc::handler_error);
}

/** A generic algorithm that rebuilds rows of text from generic events.

    This independent visitor checks fragment assembly. The mapping suite
    exercises codecs::decode_into for the same row-table shape.
*/
struct row_builder {
    std::vector<std::vector<std::string>> rows;
    std::string cell;
    bool done{};

    wire::flow operator()(wire::event const& e, error_code& ec) {
        switch (e.kind) {
            case wire::event_kind::begin_array:
                if (e.depth == 1) {
                    rows.emplace_back();
                }
                break;
            case wire::event_kind::end_array: done = e.depth == 0; break;
            case wire::event_kind::text:
                cell.append(wire::as_text(e.data));
                if (!e.partial) {
                    rows.back().push_back(std::move(cell));
                    cell.clear();
                }
                break;
            default: ec = wire::errc::type_mismatch; break;
        }
        return done ? wire::flow::stop : wire::flow::next;
    }
};

void rows_from_events() {
    using rows = std::vector<std::vector<std::string>>;
    rows const want{{"a", "b,b", "c\"d"}, {"", "x", ""}};
    constexpr auto input = "a,\"b,b\",\"c\"\"d\"\r\n,x,\r\n"sv;
    // The push parser at every split: fragments concatenate to the values.
    for (std::size_t k = 0; k <= input.size(); ++k) {
        row_builder b;
        csv::adapters::wire_parser<row_builder&> p(csv::parse_options(), b);
        error_code ec;
        p.write_some(true, input.substr(0, k), ec);
        p.write_some(false, input.substr(k), ec);
        BOOST_TEST(!ec);
        BOOST_TEST(b.done);
        BOOST_TEST(b.rows == want);
    }
    // The cursor, through wire::drive.
    row_builder b;
    error_code ec;
    csv::wire_cursor c(input, ec);
    BOOST_TEST(wire::drive(c, b, ec) == wire::drive_status::stopped);
    BOOST_TEST(!ec);
    BOOST_TEST(b.rows == want);
}

/** Forward every event of a cursor into an encoder. */
std::string forward(std::string_view input, csv::parse_options const& in,
                    csv::encode_options const& out, error_code& ec) {
    std::string text;
    csv::string_sink sink(text);
    csv::encoder e(sink, out);
    csv::adapters::event_writer<decltype(e)> w{.out = e, .depth = 0};
    wire::encoder_visitor<decltype(w)> v{.writer = w};
    csv::wire_cursor c(input, ec, in);
    if (ec) {
        return {};
    }
    wire::drive(c, v, ec);
    if (!ec && !e.done()) {
        ec = csv::errc::invalid_state;
    }
    return text;
}

void lossless_forward() {
    auto const canonical = std::to_array<std::string_view>({
        f1,
        "name,length\r\ndemo,42\r\n",
        "\"\"\r\n",
        ",\r\n",
        "a,\"\"\"\"\r\nb,\" \r\n\"\r\n",
        "\"\xEF\xBB\xBF"
        "a\"\r\n",
        "",
    });
    for (auto const input : canonical) {
        error_code ec;
        BOOST_TEST_EQ(forward(input, {}, {}, ec), input);
        BOOST_TEST(!ec);
    }
    // With a header and another dialect on both sides.
    csv::dialect const d{
        .delimiter = ';',
        .quote = '\'',
        .breaks = csv::line_breaks::crlf_or_lf,
        .header = csv::header_row::present,
    };
    error_code ec;
    constexpr auto semi = "h1;h2\n'a;b';'it''s'\n"sv;
    BOOST_TEST_EQ(
        forward(semi, {.dialect = d}, {.dialect = d, .terminator = csv::line_break::lf}, ec), semi);
    BOOST_TEST(!ec);
    // A non-canonical input keeps its values but not its spelling.
    BOOST_TEST_EQ(forward("\"a\",b", {}, {}, ec), "a,b\r\n");
    BOOST_TEST(!ec);
}

// An event producer can reuse its buffer immediately after each callback.
// Delay delivery until the entire row has been forwarded, including both
// pieces of a field split at an escaped quote.
void deferred_packet() {
    wire::packet packet;
    csv::encoder e{wire::packet_sink{&packet}};
    csv::adapters::event_writer<decltype(e)> w{.out = e, .depth = 0};
    error_code ec;
    wire::event open{};
    open.kind = wire::event_kind::begin_array;
    wire::event close{};
    close.kind = wire::event_kind::end_array;
    wire::forward(open, w, ec);
    BOOST_TEST(!ec);
    wire::forward(open, w, ec);
    BOOST_TEST(!ec);

    std::array<char, 3> slot{};
    for (auto const text : {"abc"sv, "d,e"sv, "f\"g"sv}) {
        text.copy(slot.data(), slot.size());
        wire::forward(wire::make_text(std::string_view(slot.data(), slot.size())), w, ec);
        BOOST_TEST(!ec);
        slot.fill('z');
    }
    wire::forward(close, w, ec);
    BOOST_TEST(!ec);
    wire::forward(close, w, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(e.done());

    constexpr auto expected = "abc,\"d,e\",\"f\"\"g\"\r\n"sv;
    BOOST_TEST_EQ(e.bytes_written(), expected.size());
    std::array<std::byte, expected.size()> output{};
    BOOST_TEST_EQ(packet.copy_into(output), output.size());
    BOOST_TEST(packet.empty());
    BOOST_TEST_EQ(wire::as_text(output), expected);
}

void lossy_forward() {
    std::string text;
    csv::string_sink sink(text);
    csv::encoder e(sink);
    csv::adapters::event_writer<decltype(e)> w{.out = e, .depth = 0};
    error_code ec;
    wire::event open{};
    open.kind = wire::event_kind::begin_array;
    wire::forward(open, w, ec);
    wire::forward(open, w, ec);
    BOOST_TEST(!ec);
    // A number would come back as text: refused, nothing written.
    wire::forward(wire::make_integer(5), w, ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    ec.clear();
    wire::event part = wire::make_text("x");
    part.partial = true;
    wire::forward(part, w, ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    ec.clear();
    wire::event map{};
    map.kind = wire::event_kind::begin_map;
    wire::forward(map, w, ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    ec.clear();
    wire::forward(wire::make_bytes(wire::as_bytes("b")), w, ec);
    BOOST_TEST(ec == wire::errc::unsupported_value);
    ec.clear();
    // A third level is no table.
    wire::forward(open, w, ec);
    BOOST_TEST(ec == csv::errc::unsupported_shape);
    ec.clear();
    BOOST_TEST(text.empty());
    wire::forward(wire::make_text("ok"), w, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(text, "ok");
    // Text outside a row.
    std::string other;
    csv::string_sink s2(other);
    csv::encoder e2(s2);
    csv::adapters::event_writer<decltype(e2)> w2{.out = e2, .depth = 0};
    wire::forward(wire::make_text("root"), w2, ec);
    BOOST_TEST(ec == csv::errc::unsupported_shape);
}

}  // namespace

int main() {
    event_mapping();
    pause_skip_and_failure();
    rows_from_events();
    lossless_forward();
    deferred_packet();
    lossy_forward();
    return boost::report_errors();
}
