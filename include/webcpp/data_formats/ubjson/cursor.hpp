// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_CURSOR_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/machine.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>
#include <webcpp/data_formats/ubjson/workspace.hpp>

#include <webcpp/wire/event.hpp>

#include <boost/assert.hpp>
#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>
#include <boost/throw_exception.hpp>

#include <cstddef>
#include <optional>
#include <ranges>

namespace webcpp::data_formats::ubjson {

/** A pull cursor over stable input, stepping the library's token machine.

    The cursor is primed by its constructor: unless done(), current() is the
    first event. Every event is complete: the whole input is available, so
    strings, keys and numbers are never fragmented, and a truncated input is
    the error `incomplete`, distinct from the normal end. No-op bytes are
    consumed silently. The cursor follows the Wire cursor contract and
    satisfies `wire::event_cursor`: current() converts to `wire::event`, and
    wire_event() returns the same projection.

    Payload slices borrow the input, or the cursor itself for a fixed payload
    (never for a stable input in practice), and are valid until the next call
    of next() or skip(). Keep the input alive and unchanged.
*/
class cursor {
    using code = boost::system::error_code;

    byte_view input_;
    ubjson::framing framing_;
    detail::machine machine_;
    std::size_t position_{};
    code error_;
    std::size_t error_offset_{};
    bool done_{};
    bool roots_{};

    void stop(code ec, std::size_t at) noexcept {
        error_ = ec;
        error_offset_ = at;
        done_ = true;
    }

    /** Move to the next non-no-op event, the normal end or a failure. */
    void advance() {
        for (;;) {
            if (machine_.done()) {
                if (framing_ == framing::single) {
                    position_ += detail::leading_noops(input_.subspan(position_));
                    if (position_ != input_.size()) {
                        {
                            stop(make_error_code(errc::trailing_data), position_);
                        }
                        return;
                    }
                    done_ = true;
                    return;
                }
                machine_.restart();
            }
            auto const s = machine_.next(input_.subspan(position_), true);
            position_ += s.consumed;
            switch (s.result) {
                case detail::machine::status::failed: {
                    stop(machine_.error(), machine_.error_offset());
                    return;
                }
                case detail::machine::status::need_input:
                    // Only no-op bytes since the last root boundary.
                    if (framing_ == framing::single && !roots_) {
                        {
                            stop(make_error_code(errc::incomplete), position_);
                        }
                        return;
                    }
                    done_ = true;
                    return;
                case detail::machine::status::complete: continue;
                case detail::machine::status::event:
                    if (machine_.current().kind == event_kind::noop) {
                        continue;
                    }
                    roots_ = true;
                    return;
            }
        }
    }

public:
    // readability-trailing-comma takes the comma after an empty {} argument for a
    // trailing comma of that list.
    // NOLINTBEGIN(readability-trailing-comma)
    /** Bind stable input and read the first event.

        A failure while priming is stored: done() is true and next() reports it.
        @param input Bytes kept alive and unchanged while the cursor is used.
        @param options Budgets of each root.
        @param mode One root, or a sequence of roots.
    */
    explicit cursor(byte_view input, parse_options const& options = {},
                    ubjson::framing mode = framing::single)
        : input_(input), framing_(mode), machine_(options.limits) {
        advance();
    }

    /** Bind stable input and read the first event, reporting a priming failure.
        @param input Bytes kept alive and unchanged while the cursor is used.
        @param ec Cleared, or the failure that ended priming.
        @param options Budgets of each root.
        @param mode One root, or a sequence of roots.
    */
    cursor(byte_view input, code& ec, parse_options const& options = {},
           ubjson::framing mode = framing::single)
        : cursor(input, options, mode) {
        ec = error_;
    }

    /** Refuse a temporary owning range: its bytes would expire before the events.
        @tparam R The rejected owning range.
    */
    template <class R>
        requires(std::ranges::contiguous_range<R> && !std::ranges::borrowed_range<R>)
    explicit cursor(R&&, parse_options const& = {}, ubjson::framing = framing::single) = delete;
    // NOLINTEND(readability-trailing-comma)

    /** Whether the cursor is exhausted or failed.
        @return True at the normal end and after a failure.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The current event.
        @pre !done().
        @return A reference valid until the next call of next() or skip().
    */
    [[nodiscard]] event const& current() const noexcept {
        BOOST_ASSERT(!done_);
        return machine_.current();
    }

    /** The current event projected onto the shared Wire event.
        @pre !done().
        @return The generic event, borrowing the same payload.
    */
    [[nodiscard]] wire::event wire_event() const noexcept { return current().to_wire(); }

    /** The sticky failure.
        @return The error that ended the cursor, or success.
    */
    [[nodiscard]] code error() const noexcept { return error_; }

    /** Absolute offset of the failure.
        @return The offset of the offending byte, or of the end of a truncated input.
    */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Advance by one event.

        Exhaustion makes done() true with ec clear; a failure sets ec, makes
        done() true and is reported again by every later call.
        @param ec Cleared, or the failure.
    */
    void next(code& ec) {
        if (!done_) {
            advance();
        }
        ec = error_;
    }

    /** Consume the subtree opened by the current begin event, or the current
        scalar, and stop on the event after it.

        Fixed-size elements of optimized arrays are consumed in bulk without
        events.
        @param ec Cleared, or the failure.
    */
    void skip(code& ec) {
        if (done_) {
            ec = error_;
            return;
        }
        auto const& e = machine_.current();
        if (e.kind == event_kind::array_begin || e.kind == event_kind::object_begin) {
            auto const depth = machine_.depth();
            machine_.collapse(true);
            while (!done_ && machine_.depth() >= depth) {
                advance();
            }
            machine_.collapse(false);
            // The machine stopped on the end event of the subtree.
        }
        if (!done_) {
            advance();
        }
        ec = error_;
    }

#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    /** Advance by one event, throwing boost::system::system_error on failure. */
    void next() {
        code ec;
        next(ec);
        if (ec) {
            boost::throw_exception(boost::system::system_error(ec), BOOST_CURRENT_LOCATION);
        }
    }

    /** Skip the current subtree, throwing boost::system::system_error on failure. */
    void skip() {
        code ec;
        skip(ec);
        if (ec) {
            boost::throw_exception(boost::system::system_error(ec), BOOST_CURRENT_LOCATION);
        }
    }
#endif
};

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_CURSOR_HPP
