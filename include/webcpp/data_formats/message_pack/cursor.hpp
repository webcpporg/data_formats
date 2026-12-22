// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_CURSOR_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/detail/machine.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <ranges>

namespace webcpp::data_formats::message_pack {

/** A pull source of native events over a stable, complete buffer.

    The cursor is primed by its constructor: unless done(), current() is
    the first event. It steps the library's single recognizer over the
    whole remaining input as final, so every str, bin and ext payload is
    one event borrowing the input, and a truncated document is the error
    incomplete, never a silent end. next() advances by one event; at the
    normal end done() becomes true with no error. The first failure makes
    done() true and is reported by every later call; error() and
    error_offset() keep it. With framing::single, bytes after the root are
    trailing_data; with framing::sequence, roots follow one another and an
    empty input has no event. Budgets apply per root; offsets are absolute
    in the input.

    The cursor models webcpp::wire::event_cursor: current() converts to
    wire::event, and skip() consumes a whole container.
*/
class cursor {
    byte_view input_;
    framing framing_;
    detail::machine machine_;
    std::size_t position_{};
    boost::system::error_code error_;
    std::size_t error_offset_{};
    bool done_{};

    void stop(errc why, std::size_t at) noexcept {
        error_ = make_error_code(why);
        error_offset_ = at;
        done_ = true;
    }

    void advance() {
        for (;;) {
            if (framing_ == framing::sequence && machine_.at_root_start() &&
                position_ == input_.size()) {
                done_ = true;
                return;
            }
            auto const s = machine_.next(input_.subspan(position_), true);
            position_ += s.consumed;
            switch (s.what) {
                case detail::outcome::event: return;
                case detail::outcome::complete:
                    if (framing_ == framing::single) {
                        if (position_ != input_.size()) {
                            stop(errc::trailing_data, position_);
                            return;
                        }
                        done_ = true;
                        return;
                    }
                    machine_.reset(position_);
                    continue;
                case detail::outcome::need_input: {
                    stop(errc::incomplete, position_);
                    return;
                }
                case detail::outcome::failed: {
                    stop(machine_.error(), machine_.error_offset());
                    return;
                }
            }
        }
    }

public:
    /** Bind stable input and deliver the first event.

        A failure while priming is kept: done() is true, error() reports it
        and next() repeats it.
        @param input Encoded bytes that outlive the cursor and its events.
        @param options Budgets and policies, per root.
        @param mode One root, or a sequence of roots.
    */
    explicit cursor(byte_view input, parse_options const& options = parse_options(),
                    framing mode = framing::single)
        : input_(input), framing_(mode), machine_(options) {
        advance();
    }

    /** Bind stable input with caller nesting storage and deliver the first event.
        @param input Encoded bytes that outlive the cursor and its events.
        @param work Frames kept alive, and not shared, as long as the cursor.
        @param options Budgets and policies, per root.
        @param mode One root, or a sequence of roots.
    */
    cursor(byte_view input, parser_workspace work, parse_options const& options = parse_options(),
           framing mode = framing::single)
        : input_(input), framing_(mode), machine_(options, work) {
        advance();
    }

    /** Bind stable input, deliver the first event and report a priming failure.
        @param input Encoded bytes that outlive the cursor and its events.
        @param ec Cleared on success, else the failure that ends the cursor.
        @param options Budgets and policies, per root.
        @param mode One root, or a sequence of roots.
    */
    cursor(byte_view input, boost::system::error_code& ec,
           parse_options const& options = parse_options(), framing mode = framing::single)
        : cursor(input, options, mode) {
        ec = error_;
    }

    /** A temporary owning range cannot back borrowed events.
        @tparam R The rejected owning range.
        @param input The rejected temporary.
        @param options Budgets and policies.
        @param mode Framing.
    */
    template <class R>
        requires(std::ranges::contiguous_range<R> && !std::ranges::borrowed_range<R>)
    explicit cursor(R&& input, parse_options const& options = parse_options(),
                    framing mode = framing::single) = delete;

    /** A temporary owning range cannot back borrowed events.
        @tparam R The rejected owning range.
        @param input The rejected temporary.
        @param ec Unused.
        @param options Budgets and policies.
        @param mode Framing.
    */
    template <class R>
        requires(std::ranges::contiguous_range<R> && !std::ranges::borrowed_range<R>)
    cursor(R&& input, boost::system::error_code& ec, parse_options const& options = parse_options(),
           framing mode = framing::single) = delete;

    /** A temporary owning range cannot back borrowed events.
        @tparam R The rejected owning range.
        @param input The rejected temporary.
        @param work Unused.
        @param options Budgets and policies.
        @param mode Framing.
    */
    template <class R>
        requires(std::ranges::contiguous_range<R> && !std::ranges::borrowed_range<R>)
    cursor(R&& input, parser_workspace work, parse_options const& options = parse_options(),
           framing mode = framing::single) = delete;

    /** Whether the cursor is exhausted or failed.
        @return True when no current event remains.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The current event.
        @pre !done().
        @return An event valid until the next call of next() or skip().
    */
    [[nodiscard]] event const& current() const noexcept { return machine_.current(); }

    /** Advance by one event.
        @param ec Cleared at the normal end, else the sticky failure.
    */
    void next(boost::system::error_code& ec) {
        if (!done_) {
            advance();
        }
        ec = error_;
    }

    /** Consume the current value: a scalar, or a container through its end event.
        @param ec Cleared on success, else the sticky failure.
    */
    void skip(boost::system::error_code& ec) {
        if (!done_) {
            auto const& e = machine_.current();
            if (e.kind == event_kind::begin_array || e.kind == event_kind::begin_map) {
                auto const depth = e.depth;
                bool closed = false;
                while (!done_ && !closed) {
                    advance();
                    auto const& now = machine_.current();
                    closed = !done_ && now.depth == depth &&
                             (now.kind == event_kind::end_array || now.kind == event_kind::end_map);
                }
            }
            if (!done_) {
                advance();
            }
        }
        ec = error_;
    }

    /** The sticky failure.
        @return The first error, or success.
    */
    [[nodiscard]] boost::system::error_code error() const noexcept { return error_; }

    /** Where the sticky failure was detected.
        @return The absolute offset of the failing token or of the end of input.
    */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Bytes consumed so far.
        @return The absolute offset of the next unread byte.
    */
    [[nodiscard]] std::size_t position() const noexcept { return position_; }

    /** Restart over new stable input with the same options, framing and storage.
        @param input Encoded bytes that outlive the cursor and its events.
    */
    void reset(byte_view input) {
        input_ = input;
        machine_.reset();
        position_ = 0;
        error_.clear();
        error_offset_ = 0;
        done_ = false;
        advance();
    }
};

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_CURSOR_HPP
