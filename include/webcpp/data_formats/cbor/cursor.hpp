// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_CBOR_CURSOR_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/machine.hpp>
#include <webcpp/data_formats/cbor/events.hpp>

#include <ranges>

namespace webcpp::data_formats::cbor {

/** Explicit complete-buffer cursor framing. */
enum class cursor_mode {
    /** Require exactly one root and reject trailing bytes. */ single,
    /** Accept zero or more consecutive complete roots. */ sequence,
};

/** A complete-buffer pull cursor sharing the incremental parser's event engine.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits = default_traits>
class basic_cursor {
    /** Original immutable encoded input. */
    bytes_view input_;
    /** Selected single-item or sequence framing. */
    cursor_mode mode_;
    /** The recognizer owns the position, limits and first diagnostic. */
    detail::machine<Traits> machine_;

public:
    /** Binds immutable input without retaining external parser scratch.
     @param input Encoded bytes that outlive the cursor and borrowed event payloads.
     @param options Limits for the full cursor traversal.
     @param mode Explicit root framing.
    */
    explicit basic_cursor(bytes_view input, read_options options = read_options(),
                          cursor_mode mode = cursor_mode::single)
        : input_(input), mode_(mode), machine_(options) {}

    /** Refuses borrowing a temporary owning contiguous range.
     @tparam Range The rejected owning range.
     @param input The rejected temporary.
     @param options Runtime limits.
     @param mode Explicit root framing.
    */
    template <class Range>
        requires(std::ranges::contiguous_range<Range> && !std::ranges::borrowed_range<Range>)
    basic_cursor(Range&& input, read_options options = read_options(),
                 cursor_mode mode = cursor_mode::single) = delete;

    /** Delivers one accepted event, normal end or the sticky first failure.
     @return An event descriptor, nullopt for normal end, or an owned diagnostic.
     @note Payloads borrow the original immutable input; no transport buffer is owned.
    */
    [[nodiscard]] basic_result<std::optional<basic_event_view<Traits>>, Traits> next() {
        const auto ready = machine_.prepare(input_.size());
        if (!ready) {
            return ready.error();
        }
        auto position = machine_.offset();
        if (machine_.complete()) {
            if (position == input_.size()) {
                return std::optional<basic_event_view<Traits>>{};
            }
            if (mode_ == cursor_mode::single) {
                return machine_.poison(detail::failure<Traits>(
                    errc::trailing_data, error_stage::syntax, position, position));
            }
            machine_.next_root();
        } else if (mode_ == cursor_mode::sequence && input_.empty()) {
            return std::optional<basic_event_view<Traits>>{};
        }
        auto event = machine_.next_event(input_, position);
        if (!event) {
            return machine_.poison(event.error());
        }
        if (!*event) {
            return machine_.unexpected_end();
        }
        return event;
    }

    /** Starts a new traversal over replacement input with the current options and mode.
     @param input New borrowed immutable bytes.
    */
    void reset(bytes_view input) {
        input_ = input;
        machine_.reset();
    }

    /** Rebinds input, options and framing for a new independent traversal.
     @param input New borrowed immutable bytes.
     @param options New runtime limits.
     @param mode New framing mode.
    */
    void reset(bytes_view input, read_options options, cursor_mode mode) {
        input_ = input;
        mode_ = mode;
        machine_.reset(options);
    }

    /** Refuses to rebind the cursor to a temporary owning contiguous range.
        @tparam Range The rejected owning range.
        @param input The rejected temporary.
        @param options Runtime limits.
        @param mode Explicit root framing.
    */
    template <class Range>
        requires(std::ranges::contiguous_range<Range> && !std::ranges::borrowed_range<Range>)
    void reset(Range&& input, read_options options = read_options(),
               cursor_mode mode = cursor_mode::single) = delete;
};

/** Default-capacity complete-buffer cursor. */
using bytes_cursor = basic_cursor<>;

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_CURSOR_HPP
