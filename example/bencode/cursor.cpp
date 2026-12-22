// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/cursor.hpp>

#include <iostream>
#include <string_view>

namespace be = webcpp::data_formats::bencode;

namespace {
// Advance to the end of the byte string that starts at the current event.
// The input is stable, so the payload can be read from it directly.
std::string_view string_value(be::cursor& events, boost::system::error_code& ec) {
    while (!events.done() && events.current().type != be::event_kind::bytes_end) {
        events.next(ec);
    }
    if (events.done()) {
        return {};
    }
    auto const& end = events.current();
    return be::as_text(events.input().subspan(end.payload, end.count));
}
}  // namespace

int main() {
    // A KRPC query and its reply, back to back in one buffer.
    constexpr std::string_view input =
        "d1:ad2:id20:abcdefghij0123456789e1:q4:ping1:t2:aa1:y1:qe"
        "d1:rd2:id20:mnopqrstuvwxyz123456e1:t2:aa1:y1:re";
    be::cursor events(be::as_bytes(input), be::parse_options(), be::cursor_mode::sequence);
    boost::system::error_code ec;
    while (!events.done()) {
        auto const& e = events.current();
        if (e.type == be::event_kind::document_begin) {
            std::cout << "Message at byte " << e.begin << '\n';
        }
        if (e.type == be::event_kind::key && events.depth() == 1) {
            auto const key = be::as_text(e.data);
            events.next(ec);
            if (key == "t" || key == "y") {
                std::cout << "  " << key << " = " << string_value(events, ec) << '\n';
                events.next(ec);
            } else {
                // The skipped value is still checked, including its key order.
                std::cout << "  skip " << key << '\n';
                events.skip(ec);
            }
            continue;
        }
        events.next(ec);
    }
    if (ec) {
        return 1;
    }

    // A truncated message is a failure, never a normal end of input.
    be::cursor cut(be::as_bytes(input.substr(0, 20)));
    while (!cut.done()) {
        cut.next(ec);
    }
    if (auto const failure = cut.failure()) {
        std::cout << "Truncated: " << ec.message() << " at byte " << failure->offset.value << '\n';
    }
}

// end::program[]
