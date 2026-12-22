// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_CSV_CURSOR_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/detail/machine.hpp>
#include <webcpp/data_formats/csv/diagnostic.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/options.hpp>
#include <webcpp/data_formats/csv/source.hpp>
#include <webcpp/data_formats/csv/views/field.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <string_view>

namespace webcpp::data_formats::csv {

/** Which events a cursor presents. */
enum class framing : std::uint8_t {
    /** One root: table_begin, the records, table_end. */
    table,
    /** A sequence of roots: each record from row_begin to row_end, no table events. */
    rows,
};

/** A pull reader of native events over a stable buffer.

    The cursor steps the shared recognizer over the whole input, which is
    final, so the input can never starve: a truncated table shows as the
    error the grammar gives it (an unterminated quote, a bare CR) or as a
    shorter, valid table. It is primed by its constructor: unless done(),
    current() is the first event. Pieces borrow the input. A failure makes
    done() true and is sticky. Header names are owned by the cursor.
*/
class cursor {
    std::string_view input_;
    detail::machine machine_;
    boost::system::error_code error_;
    std::size_t consumed_{};
    csv::framing framing_;
    bool done_{};

    void step(boost::system::error_code& ec) {
        for (;;) {
            auto const s = machine_.next(input_.substr(consumed_), true);
            consumed_ += s.consumed;
            if (s.what != detail::signal::event) {
                // A final step either produces an event or fails.
                error_ = s.what == detail::signal::error ? machine_.failure().code
                                                         : make_error_code(errc::invalid_state);
                done_ = true;
                ec = error_;
                return;
            }
            auto const kind = machine_.current().kind;
            if (framing_ == framing::rows &&
                (kind == event_kind::table_begin || kind == event_kind::table_end)) {
                if (kind == event_kind::table_end) {
                    done_ = true;
                    return;
                }
                continue;
            }
            return;
        }
    }

public:
    /** Prime a cursor, reporting a failure through an error code.
        @tparam R Stable input.
        @param input Whole table, kept alive and unchanged while the cursor and
        its events are used.
        @param ec Set when the first event cannot be produced.
        @param options Dialect and budgets.
        @param frame Root framing.
        @param resource Resource for the header names, kept alive by the caller.
    */
    template <stable_input R>
    cursor(R&& input, boost::system::error_code& ec, parse_options const& options = parse_options(),
           csv::framing frame = framing::table,
           std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : input_(as_text(input)), machine_(options, resource), framing_(frame) {
        ec.clear();
        step(ec);
    }

#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    /** Prime a cursor, throwing when the first event cannot be produced.
        @tparam R Stable input.
        @param input Whole table, kept alive and unchanged.
        @param options Dialect and budgets.
        @param frame Root framing.
        @param resource Resource for the header names.
        @par Exceptions
        Throws boost::system::system_error with the failure.
    */
    template <stable_input R>
    explicit cursor(R&& input, parse_options const& options = parse_options(),
                    csv::framing frame = framing::table,
                    std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : input_(as_text(input)), machine_(options, resource), framing_(frame) {
        boost::system::error_code ec;
        step(ec);
        if (ec) {
            boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
        }
    }
#endif

    /** A cursor owns header names and is not copied implicitly. */
    cursor(cursor const&) = delete;
    /** A cursor is not copy-assigned. */
    cursor& operator=(cursor const&) = delete;
    /** Transfer the reading position; events of the source stay valid. */
    cursor(cursor&&) noexcept = default;

    /** Transfer the reading position.

        The header names move with their memory resource, so nothing is
        copied or allocated, whatever resource this cursor used before.
        @param other Cursor to transfer.
        @return This cursor.
    */
    cursor& operator=(cursor&& other) noexcept {
        if (this != &other) {
            std::destroy_at(this);
            std::construct_at(this, std::move(other));
        }
        return *this;
    }

    /** Release the header names. */
    ~cursor() = default;

    /** Whether no event is left, after the last one or after a failure.
        @return True when exhausted or failed.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The current event.
        @pre !done().
        @return Valid until next() or skip(); pieces borrow the input.
    */
    [[nodiscard]] event const& current() const noexcept { return machine_.current(); }

    /** The field completed by the current field_end event.
        @pre current().kind is event_kind::field_end.
        @return A view of the raw field that borrows only the input.
    */
    [[nodiscard]] views::field_view field() const noexcept {
        auto const& e = machine_.current();
        auto const begin = static_cast<std::size_t>(e.offset);
        auto const size = static_cast<std::size_t>(e.end - e.offset);
        return views::detail::field_access::make(std::string_view(input_.data() + begin, size),
                                                 begin, static_cast<std::size_t>(e.escapes),
                                                 machine_.options().dialect.quote);
    }

    /** Advance by one event.

        Exhaustion makes done() true with ec clear. A failure sets ec, makes
        done() true and is reported again by every later call.
        @param ec Cleared on success, else the sticky failure.
    */
    void next(boost::system::error_code& ec) {
        ec = error_;
        if (done_) {
            return;
        }
        if (machine_.finished()) {
            done_ = true;
            return;
        }
        step(ec);
    }

    /** Consume the current event and everything it opens.

        On table_begin, row_begin or field_part the cursor moves past the
        matching table_end, row_end or field_end; on any other event this is
        next().
        @param ec Cleared on success, else the sticky failure.
    */
    void skip(boost::system::error_code& ec) {
        ec = error_;
        if (done_) {
            return;
        }
        event_kind until{};
        switch (current().kind) {
            case event_kind::table_begin: until = event_kind::table_end; break;
            case event_kind::row_begin: until = event_kind::row_end; break;
            case event_kind::field_part: until = event_kind::field_end; break;
            default: next(ec); return;
        }
        while (!done_ && current().kind != until) {
            next(ec);
            if (ec) {
                return;
            }
        }
        next(ec);
    }

    /** Where the cursor stands, or where it failed.
        @return Absolute offset, record and field.
    */
    [[nodiscard]] position location() const noexcept { return machine_.location(); }

    /** The sticky failure.
        @return The error, or success.
    */
    [[nodiscard]] boost::system::error_code error() const noexcept { return error_; }

    /** The selected framing.
        @return The framing given at construction.
    */
    [[nodiscard]] csv::framing frame() const noexcept { return framing_; }

    /** The options in effect.
        @return Dialect and budgets.
    */
    [[nodiscard]] parse_options const& options() const noexcept { return machine_.options(); }

    /** Number of header names read so far; complete after the header's row_end.
        @return Zero without a header.
    */
    [[nodiscard]] std::size_t header_size() const noexcept { return machine_.header().size(); }

    /** One header name, owned by the cursor.
        @param i Index below header_size().
        @return Its unescaped bytes.
    */
    [[nodiscard]] std::string_view header_name(std::size_t i) const noexcept {
        return machine_.header()[i];
    }
};

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_CURSOR_HPP
