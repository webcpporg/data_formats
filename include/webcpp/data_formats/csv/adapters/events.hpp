// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ADAPTERS_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_CSV_ADAPTERS_EVENTS_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/basic_parser.hpp>
#include <webcpp/data_formats/csv/cursor.hpp>
#include <webcpp/data_formats/csv/events.hpp>

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::csv::adapters {

/** Map one native event to its generic Wire event.

    A table is a sequence of rows and a row a sequence of text fields:
    table_begin and row_begin are `begin_array`, row_end and table_end are
    `end_array`, a field_part is a `text` fragment (`partial`) and a
    field_end the final, possibly empty, text fragment of its field, whose
    `count` is the total unescaped length. Columns are never keys: a header
    is the first row. Counts of tables and rows are not announced, because
    a stream does not know them in advance. With framing::rows each row is a
    root. `offset` is the native offset: of the first data byte for the
    table, of the record, of the piece, or of the raw field for field_end.
    The 64-bit stream position survives conversion on 32-bit targets.
    @param e Native event; the result borrows its piece.
    @param frame Root framing: table or rows.
    @return The generic event, with its position and depth.
*/
[[nodiscard]] inline wire::event to_wire(event const& e, framing frame = framing::table) noexcept {
    wire::event out{};
    std::uint32_t const rows = frame == framing::table ? 1 : 0;
    out.offset = e.offset;
    switch (e.kind) {
        case event_kind::table_begin:
        case event_kind::table_end:
            out.kind = e.kind == event_kind::table_begin ? wire::event_kind::begin_array
                                                         : wire::event_kind::end_array;
            out.where = wire::position::root;
            break;
        case event_kind::row_begin:
        case event_kind::row_end:
            out.kind = e.kind == event_kind::row_begin ? wire::event_kind::begin_array
                                                       : wire::event_kind::end_array;
            out.depth = rows;
            out.where = rows != 0 ? wire::position::element : wire::position::root;
            break;
        case event_kind::field_part:
        case event_kind::field_end:
            out.kind = wire::event_kind::text;
            out.partial = e.kind == event_kind::field_part;
            out.data = wire::as_bytes(e.data);
            if (!out.partial) {
                out.count = e.size;
            }
            out.depth = rows + 1;
            out.where = wire::position::element;
            break;
    }
    return out;
}

/** A basic_parser handler that drives a Wire visitor with generic events.

    Each native event is mapped by to_wire and offered to the visitor. A
    visitor that returns wire::flow::stop pauses the parser right after
    that event: write_some returns the bytes consumed through it, and the
    next write, given the following bytes, continues with the next event.
    wire::flow::skip on a begin event consumes the row or the table without
    delivering it, across any number of writes. A visitor error becomes the
    parser's sticky failure. Text fragments borrow the current write's input
    and expire when the visitor returns.
    @tparam Visitor A wire::visitor owned by value, or an lvalue reference type.
*/
template <class Visitor>
    requires wire::visitor<std::remove_reference_t<Visitor>>
class wire_handler {
    Visitor visitor_;
    framing frame_;
    std::uint64_t skipping_{};
    bool pause_{};

public:
    /** Take the visitor.
        @param visitor The consumer of generic events.
        @param frame Framing of the generic events.
    */
    explicit wire_handler(Visitor visitor, framing frame = framing::table)
        : visitor_(std::forward<Visitor>(visitor)), frame_(frame) {}

    /** The visitor.
        @return The owned or referenced visitor.
    */
    std::remove_reference_t<Visitor>& visitor() noexcept { return visitor_; }

    /** The visitor.
        @return The owned or referenced visitor.
    */
    [[nodiscard]] std::remove_reference_t<Visitor> const& visitor() const noexcept {
        return visitor_;
    }

    /** Offer one native event to the visitor.
        @param e Native event.
        @param ec Set by the visitor on failure.
        @return False on a visitor failure.
    */
    bool on_event(event const& e, boost::system::error_code& ec) {
        if (frame_ == framing::rows &&
            (e.kind == event_kind::table_begin || e.kind == event_kind::table_end)) {
            return true;
        }
        if (skipping_ != 0) {
            if (e.kind == event_kind::table_begin || e.kind == event_kind::row_begin) {
                ++skipping_;
            } else if (e.kind == event_kind::table_end || e.kind == event_kind::row_end) {
                --skipping_;
            }
            return true;
        }
        auto const g = to_wire(e, frame_);
        auto const action = visitor_(g, ec);
        if (ec) {
            return false;
        }
        if (action == wire::flow::skip && g.kind == wire::event_kind::begin_array) {
            skipping_ = 1;
        } else if (action == wire::flow::stop) {
            pause_ = true;
        }
        return true;
    }

    /** Answer and clear a pause request.
        @return True right after the visitor returned flow::stop.
    */
    bool take_pause() noexcept { return std::exchange(pause_, false); }
};

/** An incremental CSV parser that drives a Wire visitor with generic events.
    @tparam Visitor A wire::visitor, or an lvalue reference to one.
*/
template <class Visitor>
using wire_parser = basic_parser<wire_handler<Visitor>>;

}  // namespace webcpp::data_formats::csv::adapters

#endif  // WEBCPP_DATA_FORMATS_CSV_ADAPTERS_EVENTS_HPP
