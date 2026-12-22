// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_BSON_CURSOR_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/detail/machine.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/events.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <memory_resource>
#include <ranges>

namespace webcpp::data_formats::bson {

/** A pull reader of native events over a complete, stable buffer.

    The cursor steps the same recognizer as basic_parser and the views, with
    the whole input marked final, so every length is bounded by the input
    before the first event. It is primed by its constructor: unless done(),
    current() is the first event. Payloads borrow the input, which the caller
    keeps alive and unchanged.

    Framing is explicit. `framing::single` requires one document filling the
    input (trailing bytes are trailing_data, reported by the next() that
    follows the root's end). `framing::sequence` reads consecutive documents
    until the input ends. A truncated document is an error
    (document_overrun or incomplete_document), never a normal end; normal
    exhaustion makes done() true with no error. Failures are sticky.
*/
class cursor {
    using code = boost::system::error_code;

    byte_view input_;
    detail::machine machine_;
    event current_{};
    code error_;
    std::size_t consumed_{};
    std::size_t error_offset_{};
    bson::framing framing_;
    bool done_{};

    void stop(code why, std::size_t offset) noexcept {
        error_ = why;
        error_offset_ = offset;
        done_ = true;
    }

    void advance() {
        for (;;) {
            if (machine_.done()) {
                if (consumed_ == input_.size()) {
                    done_ = true;
                    return;
                }
                if (framing_ == framing::single) {
                    stop(make_error_code(errc::trailing_data), consumed_);
                    return;
                }
                machine_.restart();
            }
            if (framing_ == framing::sequence && machine_.at_root() && consumed_ == input_.size()) {
                done_ = true;
                return;
            }
            event e;
            auto const r = machine_.step(input_.subspan(consumed_), true, e);
            consumed_ += r.consumed;
            switch (r.status) {
                case detail::step_status::event: current_ = e; return;
                case detail::step_status::done: continue;
                case detail::step_status::failed:
                    stop(make_error_code(machine_.error()), machine_.error_offset());
                    return;
                case detail::step_status::need_more:
                    // Unreachable: final input never starves without an error.
                    stop(make_error_code(errc::invalid_state), consumed_);
                    return;
            }
        }
    }

public:
    /** Bind stable input and deliver the first event or the first failure.
        @param input Encoded bytes kept alive and unchanged by the caller.
        @param ec Cleared, or set to the failure that ended the cursor.
        @param options Limits and policies.
        @param mode Root framing.
        @param resource Non-null resource for nesting beyond 16 levels.
    */
    cursor(byte_view input, code& ec, parse_options const& options = parse_options(),
           bson::framing mode = framing::single,
           std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : input_(input), machine_(options, resource), framing_(mode) {
        advance();
        ec = error_;
    }

#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
    /** Bind stable input and deliver the first event, throwing on failure.
        @param input Encoded bytes kept alive and unchanged by the caller.
        @param options Limits and policies.
        @param mode Root framing.
        @param resource Non-null resource for nesting beyond 16 levels.
        @par Exceptions
        Throws `boost::system::system_error` when the input fails before the first event.
    */
    explicit cursor(byte_view input, parse_options const& options = parse_options(),
                    bson::framing mode = framing::single,
                    std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : input_(input), machine_(options, resource), framing_(mode) {
        advance();
        if (error_) {
            boost::system::throw_exception_from_error(error_, BOOST_CURRENT_LOCATION);
        }
    }
#endif

    /** Refuse a temporary owning range, which would leave the cursor dangling.
        @tparam R An owning contiguous range.
    */
    template <class R>
        requires(std::ranges::contiguous_range<R> && !std::ranges::borrowed_range<R>)
    cursor(R&&, code&, parse_options const& = parse_options(), bson::framing = framing::single,
           std::pmr::memory_resource* = std::pmr::get_default_resource()) = delete;

    /** Refuse a temporary owning range, which would leave the cursor dangling.
        @tparam R An owning contiguous range.
    */
    template <class R>
        requires(std::ranges::contiguous_range<R> && !std::ranges::borrowed_range<R>)
    explicit cursor(R&&, parse_options const& = parse_options(), bson::framing = framing::single,
                    std::pmr::memory_resource* = std::pmr::get_default_resource()) = delete;

    /** The current event.
        @pre !done().
        @return A reference valid until next() or skip().
    */
    [[nodiscard]] event const& current() const noexcept { return current_; }

    /** Whether the cursor is exhausted or failed.
        @return True after normal exhaustion or a failure.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The sticky failure.
        @return The first error, or a clear code.
    */
    [[nodiscard]] code error() const noexcept { return error_; }

    /** The absolute offset of the sticky failure.
        @return The offset documented for the error code.
    */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Bytes of the input consumed so far.
        @return The offset of the next byte to examine.
    */
    [[nodiscard]] std::size_t position() const noexcept { return consumed_; }

    /** The bound input.
        @return The bytes given to the constructor.
    */
    [[nodiscard]] byte_view input() const noexcept { return input_; }

    /** Advance by one event.
        @param ec Cleared, or the sticky failure.
    */
    void next(code& ec) {
        if (!done_) {
            advance();
        }
        ec = error_;
    }

    /** Consume the current value: a whole document, array or code with
        scope from its begin event through its end event, otherwise one event.

        Skipped bytes are validated exactly as delivered ones; skipping never
        accepts what reading would reject.
        @param ec Cleared, or the sticky failure.
    */
    void skip(code& ec) {
        if (done_) {
            ec = error_;
            return;
        }
        std::size_t depth = 0;
        do {
            if (opens(current_.kind)) {
                ++depth;
            } else if (closes(current_.kind) && depth != 0) {
                --depth;
            }
            advance();
        } while (depth != 0 && !done_);
        ec = error_;
    }

    /** Whether an event opens a document, an array or a code with scope.
        @param kind Event kind.
        @return True for the three begin kinds.
    */
    [[nodiscard]] static constexpr bool opens(event_kind kind) noexcept {
        return kind == event_kind::document_begin || kind == event_kind::array_begin ||
               kind == event_kind::code_with_scope_begin;
    }

    /** Whether an event closes a document, an array or a code with scope.
        @param kind Event kind.
        @return True for the three end kinds.
    */
    [[nodiscard]] static constexpr bool closes(event_kind kind) noexcept {
        return kind == event_kind::document_end || kind == event_kind::array_end ||
               kind == event_kind::code_with_scope_end;
    }
};

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_CURSOR_HPP
