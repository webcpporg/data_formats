// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_CURSOR_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/detail/reader.hpp>

#include <boost/assert.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <ranges>
#include <span>

namespace webcpp::data_formats::bencode {

/** How a cursor divides one stable buffer into roots. */
enum class cursor_mode {
    /** Read one root.

        The framing in parse_options decides whether bytes may follow it.
    */
    single,
    /** Read zero or more complete roots back to back until the input ends. */
    sequence,
};

namespace detail {

/** Hold the one event a pull step produced, relocated into the cursor input.

    The receiver never stops the reader: it accepts every event, so the
    receiver contract of the stable reader is unchanged. The reader itself
    suspends after a step once holding() is true.
*/
struct cursor_latch {
    /** The latched event with absolute offsets. */
    event current{};
    /** Absolute offset of the first byte of the current root. */
    std::size_t base{};
    /** Whether an event arrived since the latch was cleared. */
    bool held{};

    /** Latch one event and continue. */
    result<flow> operator()(event const& e) noexcept {
        current = e;
        current.begin += base;
        current.end += base;
        switch (e.type) {
            case event_kind::integer_begin:
            case event_kind::integer_part:
            case event_kind::integer_end:
            case event_kind::bytes_begin:
            case event_kind::bytes_part:
            case event_kind::bytes_end:
            case event_kind::key: current.payload += base; break;
            default: break;
        }
        held = true;
        return flow::next;
    }

    /** Whether the reader may suspend. */
    [[nodiscard]] bool holding() const noexcept { return held; }
};

}  // namespace detail

/** Pull the native events of a stable buffer one at a time.

    A cursor is primed by its constructor: unless done(), current() is the
    first event. It delivers exactly the events, offsets and diagnostics of
    read_all() over the same input and options, in the same order, without
    a callback: document_begin, then the events of the root, then
    document_end. Offsets are absolute in the cursor input, also for the
    second and later roots of a sequence. The cursor steps the same reader as
    read_all(), validate_canonical() and parse_view(), so it checks the same
    grammar, budgets, length policy and strictly increasing keys.

    This is an input cursor. It is unrelated to bencode_cursor(), the
    argument-dependent output traversal that the serializer and Codecs use
    to write an application value.

    Payload spans in events borrow the input, which must stay alive and
    unchanged while the cursor or any extracted span is used. The event
    returned by current() itself is valid until next() or skip(). Normal
    exhaustion makes done() true with a clear error code. A failure also
    makes done() true and is sticky: every later call reports the same
    code, and failure() keeps its absolute offset. A truncated input is a
    failure (incomplete_document or incomplete_string), never an end.

    A cursor is neither copyable nor movable. It uses no dynamic memory.
    @tparam Frames Inline nesting slots used when no workspace is supplied.
    A deeper input fails with workspace_exhausted.
*/
template <std::size_t Frames = 64>
class basic_cursor {
    using code = boost::system::error_code;
    using machine = detail::reader<detail::cursor_latch>;

    byte_view input_;
    parse_options options_;
    cursor_mode mode_;
    // Frames are written by the reader before it reads them.
    std::array<parser_frame, Frames> storage_;
    parser_workspace work_;
    detail::cursor_latch latch_;
    std::optional<machine> machine_;
    std::optional<diagnostic> failure_;
    std::size_t base_{};
    std::size_t open_{};
    std::size_t depth_{};
    std::size_t consumed_{};
    bool done_{};

    static constexpr bool opening(event_kind k) noexcept {
        using enum event_kind;
        return k == document_begin || k == integer_begin || k == bytes_begin || k == array_begin ||
               k == dictionary_begin;
    }

    static constexpr bool closing(event_kind k) noexcept {
        using enum event_kind;
        return k == document_end || k == integer_end || k == bytes_end || k == array_end ||
               k == dictionary_end;
    }

    void start_root() noexcept {
        auto opts = options_;
        if (mode_ == cursor_mode::sequence) {
            opts.mode = framing::prefix;
        }
        latch_.base = base_;
        open_ = 0;
        machine_.emplace(latch_, opts, work_, input_.subspan(base_));
    }

    void reject(diagnostic d) noexcept {
        d.offset.value += base_;
        d.consumed += base_;
        consumed_ = d.consumed;
        failure_ = d;
        done_ = true;
    }

    // Track the nesting of the latched event: a container's own begin and
    // end events sit at the depth of its parent.
    void annotate() noexcept {
        auto const type = latch_.current.type;
        if (type == event_kind::array_end || type == event_kind::dictionary_end) {
            --open_;
        }
        depth_ = open_;
        if (type == event_kind::array_begin || type == event_kind::dictionary_begin) {
            ++open_;
        }
        consumed_ = latch_.current.end;
    }

    void advance() noexcept {
        for (;;) {
            latch_.held = false;
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access): start_root() engaged it
            auto const step = machine_->pull(input_.subspan(base_));
            if (!step) {
                return reject(step.error());
            }
            if (latch_.held) {
                return annotate();
            }
            auto const& made = step.unsafe_value();
            if (made.status != parse_status::item_complete) {
                return reject(fail(errc::invalid_state, made.consumed));
            }
            // The root is complete and satisfied its framing policy.
            auto const end = base_ + made.consumed;
            consumed_ = end;
            if (mode_ == cursor_mode::single || end == input_.size()) {
                done_ = true;
                return;
            }
            base_ = end;
            start_root();
        }
    }

    void prime(code* ec) noexcept {
        work_.frames = work_.frames.empty() ? std::span<parser_frame>(storage_) : work_.frames;
        if (mode_ == cursor_mode::sequence && input_.empty()) {
            done_ = true;
        } else {
            start_root();
            advance();
        }
        if (ec != nullptr) {
            *ec = last_error();
        }
    }

    bool settled(code& ec) const noexcept {
        ec = last_error();
        return done_;
    }

public:
    /** Bind a stable buffer and read up to the first event.

        A failure while priming is stored: done() is true and last_error()
        reports it.
        @tparam R Contiguous, sized and borrowed range of std::byte.
        @param input Bytes kept alive and unchanged while the cursor and its spans are used.
        @param options Budgets, length policy and, in single mode, root framing.
        @param mode One root or a sequence of roots.
    */
    template <stable_byte_range R>
    explicit basic_cursor(R&& input, parse_options const& options = parse_options(),
                          cursor_mode mode = cursor_mode::single) noexcept
        : input_(input), options_(options), mode_(mode) {
        prime(nullptr);
    }

    /** Bind a stable buffer, read up to the first event and report a failure.
        @tparam R Contiguous, sized and borrowed range of std::byte.
        @param input Bytes kept alive and unchanged while the cursor and its spans are used.
        @param options Budgets, length policy and, in single mode, root framing.
        @param mode One root or a sequence of roots.
        @param ec Cleared on success, otherwise the priming failure.
    */
    template <stable_byte_range R>
    basic_cursor(R&& input, parse_options const& options, cursor_mode mode, code& ec) noexcept
        : input_(input), options_(options), mode_(mode) {
        prime(&ec);
    }

    /** Use caller frames for nesting instead of the inline slots.
        @tparam R Contiguous, sized and borrowed range of std::byte.
        @param work Exclusive frame storage that outlives the cursor; an empty span selects the
       inline slots.
        @param input Bytes kept alive and unchanged while the cursor and its spans are used.
        @param options Budgets, length policy and, in single mode, root framing.
        @param mode One root or a sequence of roots.
    */
    template <stable_byte_range R>
    basic_cursor(parser_workspace work, R&& input, parse_options const& options = parse_options(),
                 cursor_mode mode = cursor_mode::single) noexcept
        : input_(input), options_(options), mode_(mode), work_(work) {
        prime(nullptr);
    }

    /** Use caller frames and report a priming failure.
        @tparam R Contiguous, sized and borrowed range of std::byte.
        @param work Exclusive frame storage that outlives the cursor; an empty span selects the
       inline slots.
        @param input Bytes kept alive and unchanged while the cursor and its spans are used.
        @param options Budgets, length policy and, in single mode, root framing.
        @param mode One root or a sequence of roots.
        @param ec Cleared on success, otherwise the priming failure.
    */
    template <stable_byte_range R>
    basic_cursor(parser_workspace work, R&& input, parse_options const& options, cursor_mode mode,
                 code& ec) noexcept
        : input_(input), options_(options), mode_(mode), work_(work) {
        prime(&ec);
    }

    /** The reader refers to the cursor's own slots and latch. */
    basic_cursor(basic_cursor const&) = delete;
    /** The reader refers to the cursor's own slots and latch. */
    basic_cursor& operator=(basic_cursor const&) = delete;

    /** Check whether no event is available.
        @return True after the last event or after a failure.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** Inspect the current event.
        @return The event, with absolute offsets and spans borrowed from the input.
        @pre !done()
    */
    [[nodiscard]] event const& current() const noexcept {
        BOOST_ASSERT(!done_);
        return latch_.current;
    }

    /** Advance by one event.
        @param ec Cleared on success or normal exhaustion, otherwise the sticky failure.
    */
    void next(code& ec) noexcept {
        if (settled(ec)) {
            return;
        }
        advance();
        ec = last_error();
    }

    /** Consume the value whose first event is current, then advance past it.

        On document_begin, integer_begin, bytes_begin, array_begin or
        dictionary_begin, every event through the matching end event is
        consumed and checked. On any other event this is next(). Skipping a
        key leaves its value current.
        @param ec Cleared on success or normal exhaustion, otherwise the sticky failure.
    */
    void skip(code& ec) noexcept {
        if (settled(ec)) {
            return;
        }
        std::size_t nested = opening(latch_.current.type) ? 1 : 0;
        while (nested != 0) {
            advance();
            if (done_) {
                break;
            }
            auto const type = latch_.current.type;
            if (opening(type)) {
                ++nested;
            } else if (closing(type)) {
                --nested;
            }
        }
        if (!done_) {
            advance();
        }
        ec = last_error();
    }

    /** Inspect the stored failure.
        @return The first failure's code, or success.
    */
    [[nodiscard]] code last_error() const noexcept {
        return failure_ ? make_error_code(failure_->code) : code{};
    }

    /** Inspect the stored failure with its location.
        @return The first diagnostic, with an absolute offset and consumed count, or nothing.
    */
    [[nodiscard]] std::optional<diagnostic> const& failure() const noexcept { return failure_; }

    /** Count the containers enclosing the current event.

        A container's own begin and end events count only its parents.
        @return Zero for a root value and for the document events.
    */
    [[nodiscard]] std::size_t depth() const noexcept { return depth_; }

    /** Identify the innermost container enclosing the current event.
        @return kind::array or kind::object, or nothing at depth zero.
    */
    [[nodiscard]] std::optional<kind> parent() const noexcept {
        if (done_ || depth_ == 0) {
            return std::nullopt;
        }
        return work_.frames[depth_ - 1].type;
    }

    /** Access the bound input.
        @return The complete stable buffer passed to the constructor.
    */
    [[nodiscard]] byte_view input() const noexcept { return input_; }

    /** Count accepted input bytes.
        @return The end of the current event, of the last root after normal
        exhaustion, or the bytes accepted before a failure.
    */
    [[nodiscard]] std::size_t consumed() const noexcept { return consumed_; }
};

/** A cursor with 64 inline nesting slots, like read_all(). */
using cursor = basic_cursor<>;

}  // namespace webcpp::data_formats::bencode

#endif  // WEBCPP_DATA_FORMATS_BENCODE_CURSOR_HPP
