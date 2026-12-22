// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_CURSOR_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/adapters/wire/events.hpp>
#include <webcpp/data_formats/cbor/cursor.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/event.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <optional>
#include <ranges>

namespace webcpp::data_formats::cbor::adapters {

/** A Wire event cursor over a complete CBOR buffer.

    It steps one basic_cursor, the same engine as push parsing, and presents
    each native event that has a generic model as a wire::event, so the shared
    algorithms such as wire::drive and wire::typed_reader run over CBOR. It
    satisfies webcpp::wire::event_cursor: the constructor primes it and
    reports a priming failure through its error code, current() is valid
    until the next call of next or skip, payloads borrow the input, and a
    failure is sticky. A definite string arrives as one final event; an
    indefinite string as partial fragments and a final empty fragment.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits = default_traits>
class basic_wire_cursor {
    basic_cursor<Traits> cursor_;
    detail::event_translator<Traits> translator_{};
    wire::event current_{};
    std::optional<basic_diagnostic<Traits>> failure_{};
    bool pending_{};
    bool done_{};

    void advance() {
        if (pending_) {
            translator_.commit(current_);
            pending_ = false;
        }
        for (;;) {
            auto native = cursor_.next();
            if (!native) {
                failure_ = native.error();
                done_ = true;
                return;
            }
            auto const& event_view = *native;
            if (!event_view) {
                done_ = true;
                return;
            }
            if (auto const event = translator_.translate(*event_view)) {
                current_ = *event;
                pending_ = true;
                return;
            }
        }
    }

public:
    /** Bind immutable input, prime the first event and report a priming failure.

        A priming failure sets done() and remains available through error().
        wire::drive reports this failure even when no event was delivered.
        @param input Encoded bytes that outlive the cursor and its events.
        @param ec Cleared, or set to the priming failure.
        @param options Limits for the whole traversal.
        @param mode Single root, or a CBOR sequence.
    */
    basic_wire_cursor(bytes_view input, boost::system::error_code& ec,
                      read_options options = read_options(), cursor_mode mode = cursor_mode::single)
        : cursor_(input, options, mode) {
        advance();
        ec = error();
    }

    /** Refuse to borrow a temporary owning range.
        @tparam Range The rejected owning range.
        @param input The rejected temporary.
        @param ec Unused.
        @param options Limits.
        @param mode Framing.
    */
    template <class Range>
        requires(std::ranges::contiguous_range<Range> && !std::ranges::borrowed_range<Range>)
    basic_wire_cursor(Range&& input, boost::system::error_code& ec,
                      read_options options = read_options(),
                      cursor_mode mode = cursor_mode::single) = delete;

    /** Whether the traversal ended, normally or with a failure.
        @return True after the last event or a failure.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The current event.
        @return The event, valid until the next call of next or skip.
        @pre done() is false.
    */
    [[nodiscard]] wire::event const& current() const noexcept { return current_; }

    /** Advance by one event.
        @param ec Cleared, or set to the sticky failure.
    */
    void next(boost::system::error_code& ec) {
        if (!done_) {
            advance();
        }
        ec = error();
    }

    /** Consume one complete value starting at the current event.

        A begin event consumes its container and the matching end, a tag
        consumes the tagged value, and a partial fragment consumes the rest of
        its string. Any other event is consumed alone.
        @param ec Cleared, or set to the sticky failure.
    */
    void skip(boost::system::error_code& ec) {
        ec = error();
        std::size_t depth = 0;
        while (!ec && !done_) {
            auto const e = current_;
            bool const opens =
                e.kind == wire::event_kind::begin_array || e.kind == wire::event_kind::begin_map;
            bool const closes =
                e.kind == wire::event_kind::end_array || e.kind == wire::event_kind::end_map;
            if (opens) {
                ++depth;
            } else if (closes && depth != 0) {
                --depth;
            }
            next(ec);
            bool const completes = !opens && e.kind != wire::event_kind::tag && !e.partial;
            if (depth == 0 && completes) {
                return;
            }
        }
    }

    /** The sticky failure.
        @return The CBOR code of the first failure, or a cleared code.
    */
    [[nodiscard]] boost::system::error_code error() const noexcept {
        return failure_ ? failure_->code : boost::system::error_code();
    }

    /** The owned diagnostic of the sticky failure, with offsets and path.
        @return The diagnostic, or nullopt.
    */
    [[nodiscard]] std::optional<basic_diagnostic<Traits>> const& diagnostic() const noexcept {
        return failure_;
    }

    /** Start an independent traversal of new input, prime it and report a priming failure.
        @param input New encoded bytes that outlive the cursor and its events.
        @param ec Cleared, or set to the priming failure.
        @param options Limits.
        @param mode Framing.
    */
    void reset(bytes_view input, boost::system::error_code& ec,
               read_options options = read_options(), cursor_mode mode = cursor_mode::single) {
        cursor_.reset(input, options, mode);
        translator_.reset();
        current_ = {};
        failure_.reset();
        pending_ = false;
        done_ = false;
        advance();
        ec = error();
    }

    /** Refuse to borrow a temporary owning range.
        @tparam Range The rejected owning range.
        @param input The rejected temporary.
        @param ec Unused.
        @param options Limits.
        @param mode Framing.
    */
    template <class Range>
        requires(std::ranges::contiguous_range<Range> && !std::ranges::borrowed_range<Range>)
    void reset(Range&& input, boost::system::error_code& ec, read_options options = read_options(),
               cursor_mode mode = cursor_mode::single) = delete;
};

/** Default-capacity Wire event cursor over complete CBOR input. */
using wire_cursor = basic_wire_cursor<>;

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_CURSOR_HPP
