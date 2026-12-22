// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_WIRE_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_CSV_WIRE_CURSOR_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/cursor.hpp>
#include <webcpp/data_formats/csv/detail/header_names.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/options.hpp>
#include <webcpp/data_formats/csv/source.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/event.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <string>
#include <utility>

namespace webcpp::data_formats::csv {

/** Present a CSV cursor as a Wire event cursor.

    The generic model of a table is a sequence of rows, each a sequence of
    text fields: `begin_array` for the table and for each row, one complete
    `text` per field, `end_array` for each row and for the table. Columns
    are never presented as keys; a header is the first row. Counts are not
    announced, because a stream does not know them in advance. With
    framing::rows each row is a root.

    Every field is one event: a contiguous value borrows the input, a value
    with doubled quotes is unescaped into scratch storage owned by the
    adapter, bounded by `limits::max_field_bytes`, and valid until the next
    step. The adapter satisfies webcpp::wire::event_cursor and provides skip.
*/
class wire_cursor {
    cursor in_;
    std::pmr::memory_resource* resource_;
    // Constructed by the first value with doubled quotes, so that a table
    // without one allocates nothing for it: a standard library may allocate
    // when it constructs a string (the MSVC STL's checked iterators allocate
    // a proxy through its allocator).
    std::optional<std::pmr::string> scratch_;
    wire::event current_{};

    std::pmr::string& scratch() {
        if (!scratch_) {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
            detail::probe_proxy(resource_);
#endif
            scratch_.emplace(resource_);
        }
        return *scratch_;
    }

    [[nodiscard]] std::uint32_t base_depth() const noexcept {
        return in_.frame() == framing::table ? 1 : 0;
    }

    void load(boost::system::error_code& ec) {
        current_ = {};
        if (in_.done()) {
            return;
        }
        while (in_.current().kind == event_kind::field_part) {
            in_.next(ec);
            if (ec) {
                return;
            }
        }
        auto const& e = in_.current();
        current_.offset = e.offset;
        switch (e.kind) {
            case event_kind::table_begin:
                current_.kind = wire::event_kind::begin_array;
                current_.where = wire::position::root;
                break;
            case event_kind::table_end:
                current_.kind = wire::event_kind::end_array;
                current_.where = wire::position::root;
                break;
            case event_kind::row_begin:
            case event_kind::row_end:
                current_.kind = e.kind == event_kind::row_begin ? wire::event_kind::begin_array
                                                                : wire::event_kind::end_array;
                current_.depth = base_depth();
                current_.where =
                    (current_.depth != 0u) ? wire::position::element : wire::position::root;
                break;
            case event_kind::field_part:
            case event_kind::field_end: {
                auto const f = in_.field();
                std::string_view value;
                if (auto c = f.contiguous()) {
                    value = *c;
                } else {
                    auto& buffer = scratch();
                    buffer.clear();
                    f.append_to(buffer);
                    value = buffer;
                }
                current_ = wire::make_text(value);
                current_.offset = f.offset();
                current_.depth = base_depth() + 1;
                current_.where = wire::position::element;
                break;
            }
        }
    }

public:
    /** Prime an adapter over a whole table.
        @tparam R Stable input.
        @param input Whole table, kept alive and unchanged.
        @param ec Set when the first event cannot be produced.
        @param options Dialect and budgets.
        @param frame Root framing.
        @param resource Resource for the header names and the unescaping scratch.
    */
    template <stable_input R>
    wire_cursor(R&& input, boost::system::error_code& ec,
                parse_options const& options = parse_options(), framing frame = framing::table,
                std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : in_(std::forward<R>(input), ec, options, frame, resource), resource_(resource) {
        if (!ec) {
            load(ec);
        }
    }

    /** A Wire cursor cannot be copied. */
    wire_cursor(wire_cursor const&) = delete;
    /** A Wire cursor cannot be copy-assigned. */
    wire_cursor& operator=(wire_cursor const&) = delete;

    /** Transfer the reading position and the scratch resource. */
    wire_cursor(wire_cursor&&) noexcept = default;

    /** Transfer the reading position, keeping the target scratch resource.
        @param other Cursor to transfer.
        @return This cursor.
    */
    // Assigning across unequal PMR resources may need new storage.
    // NOLINTNEXTLINE(bugprone-exception-escape,performance-noexcept-move-constructor)
    wire_cursor& operator=(wire_cursor&& other) {
        if (this != &other) {
            if (other.scratch_) {
                scratch() = std::move(*other.scratch_);
            } else if (scratch_) {
                scratch_->clear();
            }
            in_ = std::move(other.in_);
            current_ = other.current_;
        }
        return *this;
    }

    /** Release the cursor and its scratch storage. */
    ~wire_cursor() = default;

    /** Whether no event is left.
        @return True after the last event or a failure.
    */
    [[nodiscard]] bool done() const noexcept { return in_.done(); }

    /** Report a native failure even before the first event.
        @return The sticky error, or a clear code.
    */
    [[nodiscard]] boost::system::error_code error() const noexcept { return in_.error(); }

    /** The current generic event.
        @return Valid until next() or skip().
    */
    [[nodiscard]] wire::event current() const noexcept {
        auto event = current_;
        // Short strings can live inside the cursor. Rebind after a move.
        if (event.kind == wire::event_kind::text && scratch_ && in_.current().escapes != 0) {
            event.data = wire::as_bytes(*scratch_);
        }
        return event;
    }

    /** Advance by one generic event.
        @param ec Cleared on success, else the sticky failure.
    */
    void next(boost::system::error_code& ec) {
        in_.next(ec);
        if (!ec) {
            load(ec);
        }
    }

    /** Consume the current row or table with its end, or the current field.
        @param ec Cleared on success, else the sticky failure.
    */
    void skip(boost::system::error_code& ec) {
        in_.skip(ec);
        if (!ec) {
            load(ec);
        }
    }

    /** The native cursor underneath, positioned on the current event.
        @return The cursor.
    */
    [[nodiscard]] cursor const& native() const noexcept { return in_; }
};

static_assert(wire::event_cursor<wire_cursor>);

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_WIRE_CURSOR_HPP
