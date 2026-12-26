// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_DETAIL_READER_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_DETAIL_READER_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <algorithm>
#include <boost/config.hpp>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <webcpp/data_formats/bencode/events.hpp>

namespace webcpp::data_formats::bencode {
template <std::size_t Frames>
class basic_cursor;
}  // namespace webcpp::data_formats::bencode

namespace webcpp::data_formats::bencode::detail {

/** A grammar position shared by all reader specializations. */
enum class parser_state : std::uint8_t {
    /** Notify the receiver before reading the root. */
    document_begin,
    /** Read a value, a dictionary key or a closing delimiter. */
    value,
    /** Read the signed decimal and its terminator. */
    integer,
    /** Accumulate the byte count up to the colon. */
    length,
    /** Consume the declared payload in available fragments. */
    payload,
    /** Complete a key or byte string, including an empty payload. */
    bytes_end,
    /** Deliver the final event for the root. */
    document_end,
    /** Enforce the selected framing policy after the root. */
    complete,
};

/** One input machine for stable buffers and disposable fragments.

 Structural readers forward key fragments directly to the receiver.
 Strict readers borrow keys from a stable input and compare consecutive keys
 in each active dictionary. The index builder can skip scalar callbacks and
 run the same transitions back to back inside the current bounded input span.
*/
template <class H, bool Index = false, bool Structural = false>
class reader {
    using state = parser_state;

    H& handler_;
    parse_options options_;
    parser_workspace work_;
    byte_view source_;

    state state_ = state::document_begin;
    std::optional<diagnostic> error_;
    std::size_t depth_{};
    std::size_t total_{};
    std::size_t call_start_{};
    std::size_t tokens_{};
    std::size_t start_{};
    std::size_t payload_{};
    std::size_t digits_{};
    std::size_t length_{};
    bool key_{};
    bool zero_{};
    bool negative_{};
    bool nonminimal_{};
    bool active_{};
    bool final_{};

    [[nodiscard]] parser_frame& top() noexcept { return work_.frames[depth_ - 1]; }

    BOOST_NOINLINE void reject(diagnostic d) noexcept {
        if (error_) {
            return;
        }
        d.consumed = total_ - call_start_;
        error_ = d;
    }

    BOOST_NOINLINE void reject(errc code, std::size_t at) noexcept { reject(fail(code, at)); }

    void emit(event const& e) {
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        try {
#endif
            auto action = handler_(e);
            if (!action) {
                reject(action.error());
            } else if (*action == flow::stop) {
                reject(fail(errc::handler_error, e.begin, stage::handler));
            }
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            reject(fail(errc::allocation_failure, e.begin, stage::handler));
        } catch (...) {
            reject(fail(errc::handler_error, e.begin, stage::handler));
        }
#endif
    }

    // An index never rejects a document boundary. Keep its hot
    // operations free of the general callback switch and result object.
    void open_item(event const& e, kind type) {
        if constexpr (!Index) {
            emit(e);
        } else {
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
            try {
#endif
                auto const code = handler_.open(e, type);
                if (code != errc::success) [[unlikely]] {
                    reject(fail(code, e.begin, stage::index));
                }
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
            } catch (std::bad_alloc const&) {
                reject(fail(errc::allocation_failure, e.begin, stage::index));
            } catch (...) {
                reject(fail(errc::handler_error, e.begin, stage::handler));
            }
#endif
        }
    }

    void close_item(event const& e) {
        if constexpr (Index) {
            handler_.close(e);
        } else {
            emit(e);
        }
    }

    void complete_value() noexcept {
        if (depth_ == 0) {
            state_ = state::document_end;
        } else {
            ++top().count;
            top().pending = false;
            state_ = state::value;
        }
    }

    static constexpr bool digit(std::uint8_t c) noexcept { return c >= '0' && c <= '9'; }

    static std::size_t scan_digits(byte_view part, std::size_t pos, std::size_t end) noexcept {
        while (pos < end && digit(std::to_integer<std::uint8_t>(part[pos]))) {
            ++pos;
        }
        return pos;
    }

    // Commit only complete, canonical decimals. Leave the input untouched on
    // failure so the incremental reader can report the precise failure byte.
    bool index_integer(byte_view part) {
        if (part.size() < 3) {
            return false;
        }
        std::size_t const first = part[1] == std::byte{'-'} ? 2 : 1;
        auto const room = (std::min)(options_.limits.max_integer_digits, part.size() - first);
        auto const end = scan_digits(part, first, first + room);
        if (end == first || end == part.size() || part[end] != std::byte{'e'} ||
            (part[first] == std::byte{'0'} && (first != 1 || end != 2))) {
            return false;
        }
        total_ += end + 1;
        handler_.scalar(start_, start_ + 1, total_, kind::integer, false);
        complete_value();
        return true;
    }

    // Close the innermost container at its terminator.
    BOOST_FORCEINLINE void close_container(bool dictionary) {
        if (dictionary && top().pending) {
            return reject(errc::invalid_dictionary_key, total_);
        }
        auto const closed = top();
        --depth_;
        ++total_;
        complete_value();
        close_item({
            dictionary ? event_kind::dictionary_end : event_kind::array_end,
            {},
            closed.begin,
            total_,
            0,
            closed.count,
        });
    }

    // Check the first byte of a value against the grammar and the budgets,
    // and count the token when it starts one.
    BOOST_FORCEINLINE bool admit_value(std::uint8_t c, bool dictionary) noexcept {
        auto const& lim = options_.limits;
        if (key_ && !digit(c)) {
            reject(errc::invalid_dictionary_key, total_);
            return false;
        }
        if (!digit(c) && c != 'l' && c != 'd' && c != 'i') {
            reject(errc::invalid_token, total_);
            return false;
        }
        if (depth_ && !top().pending &&
            top().count >= (dictionary ? lim.max_dictionary_entries : lim.max_array_elements)) {
            reject(errc::element_limit_exceeded, total_);
            return false;
        }
        if (tokens_ >= lim.max_tokens) {
            reject(errc::token_limit_exceeded, total_);
            return false;
        }
        ++tokens_;
        return true;
    }

    BOOST_FORCEINLINE void begin_integer(byte_view part) {
        payload_ = ++total_;
        state_ = state::integer;
        open_item({event_kind::integer_begin, {}, start_, total_, payload_}, kind::integer);
        if constexpr (Index || Structural) {
            if (!error_ && part.size() > 1) {
                integer(part.subspan(1));
            }
        }
    }

    // Open a list or a dictionary in the next frame.
    BOOST_FORCEINLINE void open_container(std::uint8_t c) {
        if (depth_ >= options_.limits.max_depth) {
            return reject(errc::depth_limit_exceeded, total_);
        }
        if (depth_ >= work_.frames.size()) {
            if constexpr (Structural && requires { handler_.grow_frames(depth_ + 1); }) {
                auto more = handler_.grow_frames(depth_ + 1);
                if (!more) {
                    return reject(more.error().code, total_);
                }
                work_.frames = *more;
            } else {
                return reject(errc::workspace_exhausted, total_);
            }
        }
        auto const type = c == 'l' ? kind::array : kind::object;
        work_.frames[depth_++] = parser_frame{
            .type = type,
            .begin = start_,
            .count = 0,
            .previous_offset = 0,
            .previous_size = 0,
            .pending = false,
        };
        ++total_;
        open_item(
            {c == 'l' ? event_kind::array_begin : event_kind::dictionary_begin, {}, start_, total_},
            type);
    }

    BOOST_FORCEINLINE void begin_value(byte_view part) {
        auto const c = std::to_integer<std::uint8_t>(part.front());
        start_ = total_;
        bool const dictionary = depth_ && top().type == kind::object;
        key_ = dictionary && !top().pending;
        if (c == 'e' && depth_ != 0) {
            return close_container(dictionary);
        }
        if (!admit_value(c, dictionary)) {
            return;
        }
        if constexpr (Index && requires { handler_.has_room(); }) {
            if (c == 'i' && handler_.has_room() && index_integer(part)) {
                return;
            }
        }
        digits_ = 0;
        negative_ = zero_ = nonminimal_ = false;
        if (digit(c)) {
            length_ = 0;
            state_ = state::length;
            if constexpr (Index || Structural) {
                read_string(part);
            }
            return;  // the length state consumes the first digit too
        }
        if (c == 'i') {
            return begin_integer(part);
        }
        open_container(c);
    }

    void finish_integer(byte_view last = {}) {
        if (digits_ == 0) {
            return reject(errc::invalid_integer, total_);
        }
        ++total_;
        complete_value();
        close_item({event_kind::integer_end, last, start_, total_, payload_, digits_});
    }

    void integer(byte_view part) {
        auto const c = std::to_integer<std::uint8_t>(part.front());
        if (c == 'e') {
            return finish_integer();
        }
        // Only the first digit carries a sign or a leading-zero rule.
        // Scan the remaining run without updating three flags per byte.
        std::size_t n{};
        if (digits_ == 0) {
            if (c == '-' && !negative_) {
                negative_ = true;
                ++n;
            }
            if (n < part.size()) {
                auto const first = std::to_integer<std::uint8_t>(part[n]);
                if (digit(first) && (!negative_ || first != '0') &&
                    options_.limits.max_integer_digits != 0) {
                    zero_ = first == '0';
                    ++digits_;
                    ++n;
                }
            }
        }
        if (digits_ != 0 && !zero_) {
            auto const room = options_.limits.max_integer_digits - digits_;
            auto const end = n + (std::min)(room, part.size() - n);
            auto const from = n;
            n = scan_digits(part, n, end);
            digits_ += n - from;
        }
        if (n == 0) {
            if (!digit(c) || zero_ || (negative_ && digits_ == 0 && c == '0')) {
                return reject(errc::invalid_integer, total_);
            }
            return reject(errc::digit_limit_exceeded, total_);
        }
        total_ += n;
        // Only the current bounded span can supply a terminator. A named
        // callback receives the last fragment and its projection together.
        if constexpr (Index || Structural) {
            if (n < part.size() && part[n] == std::byte{'e'}) {
                return finish_integer(part.first(n));
            }
        }
        if constexpr (!Index) {
            emit({event_kind::integer_part, part.first(n), start_, total_, payload_});
        }
    }

    void length(std::uint8_t c) {
        auto const& lim = options_.limits;
        if (digit(c)) {
            if (digits_ >= lim.max_length_digits) {
                return reject(errc::digit_limit_exceeded, total_);
            }
            if (digits_ == 0) {
                zero_ = c == '0';
            } else if (zero_) {
                if (options_.policy == parsing_mode::strict) {
                    return reject(errc::non_canonical_encoding, start_);
                }
                nonminimal_ = true;
            }
            auto const d = static_cast<std::size_t>(c - '0');
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            if (length_ > ((std::numeric_limits<std::size_t>::max)() - d) / 10) {
                return reject(errc::integer_overflow, total_);
            }
            if (d > lim.max_string_size || length_ > (lim.max_string_size - d) / 10) {
                return reject(errc::size_limit_exceeded, total_);
            }
            length_ = (length_ * 10) + d;
            ++digits_;
            ++total_;
            return;
        }
        if (c != ':') {
            return reject(errc::invalid_string_length, total_);
        }
        begin_bytes();
    }

    void begin_bytes() {
        payload_ = ++total_;
        state_ = length_ != 0 ? state::payload : state::bytes_end;
        if constexpr (Structural && requires { handler_.start_key(length_, start_); }) {
            if (key_) {
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
                try {
#endif
                    auto const outcome = handler_.start_key(length_, start_);
                    if (!outcome) {
                        return reject(outcome.error());
                    }
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
                } catch (std::bad_alloc const&) {
                    return reject(errc::allocation_failure, start_);
                } catch (...) {
                    return reject(errc::handler_error, start_);
                }
#endif
            }
        }
        if (!key_) {
            open_item({event_kind::bytes_begin, {}, start_, total_, payload_, length_, nonminimal_},
                      kind::byte_string);
        }
    }

    void payload(byte_view part) {
        auto const used = total_ - payload_;
        auto const left = length_ - used;
        auto const bytes = part.first((std::min)(left, part.size()));
        total_ += bytes.size();
        if (bytes.size() == left) {
            state_ = state::bytes_end;
        }
        if constexpr (!Index) {
            // A structural reader forwards key fragments. A strict reader
            // compares the whole key from the stable input at its end.
            if (key_) {
                if constexpr (Structural) {
                    emit({event_kind::key, bytes, start_, total_, payload_, length_, nonminimal_});
                }
            } else {
                emit({
                    event_kind::bytes_part,
                    bytes,
                    start_,
                    total_,
                    payload_,
                    length_,
                    nonminimal_,
                });
            }
        }
    }

    void finish_bytes() {
        if (!key_) {
            complete_value();
            close_item({event_kind::bytes_end, {}, start_, total_, payload_, length_, nonminimal_});
            return;
        }
        // The strict path stays in an else branch, so that no instantiation
        // contains unreachable code (MSVC C4702).
        if constexpr (Structural) {
            top().pending = true;
            state_ = state::value;
            if (length_ == 0) {
                emit({event_kind::key, {}, start_, total_, payload_, 0, nonminimal_});
            }
        } else {
            auto const current = source_.subspan(payload_, length_);
            if (!accept_key(current)) {
                return;
            }
            open_item({event_kind::key, current, start_, total_, payload_, length_, nonminimal_},
                      kind::byte_string);
        }
    }

    bool accept_key(byte_view current) {
        auto& frame = top();
        auto const previous = source_.subspan(frame.previous_offset, frame.previous_size);
        if (frame.count && !byte_less{}(previous, current)) {
            auto const code = byte_less{}(current, previous) ? errc::unordered_dictionary_keys
                                                             : errc::duplicate_dictionary_key;
            reject(code, start_);
            return false;
        }
        frame.previous_offset = payload_;
        frame.previous_size = length_;
        frame.pending = true;
        state_ = state::value;
        return true;
    }

    // Recognize a bounded canonical prefix without modifying the reader.
    // Longer or malformed prefixes use length() for overflow and diagnostics.
    std::size_t string_header(byte_view part, std::size_t& size) const noexcept {
        auto const& lim = options_.limits;
        auto n = std::to_integer<std::size_t>(part[0]) - '0';
        std::size_t i = 1;
        if (n != 0) {
            constexpr auto safe = std::numeric_limits<std::size_t>::digits10;
            auto const end = (std::min)({part.size(), lim.max_length_digits, std::size_t{safe}});
            while (i < end && digit(std::to_integer<std::uint8_t>(part[i]))) {
                n = (10 * n) + (std::to_integer<unsigned>(part[i]) - '0');
                ++i;
            }
        }
        if (i >= part.size() || part[i] != std::byte{':'} || i > lim.max_length_digits ||
            n > lim.max_string_size) {
            return 0;
        }
        size = n;
        return i + 1;
    }

    // Commit a string whose header and payload lie whole in the span.
    BOOST_FORCEINLINE void index_whole_string(byte_view rest, std::size_t head) {
        payload_ = start_ + head;
        total_ = payload_ + length_;
        if (key_) {
            if (!accept_key(rest.first(length_))) {
                return;
            }
        } else {
            complete_value();
        }
        handler_.scalar(start_, payload_, total_, kind::byte_string, key_);
    }

    // The span is already capped at the document budget. The index can
    // skip payloads. Structural readers must still deliver each fragment.
    void read_string(byte_view part) {
        if (auto const head = string_header(part, length_)) {
            part = part.subspan(head);
            if constexpr (Index && requires { handler_.has_room(); }) {
                if (length_ <= part.size() && handler_.has_room()) {
                    return index_whole_string(part, head);
                }
            }
            total_ += head - 1;
            begin_bytes();
            if (error_) {
                return;
            }
        }
        while (!part.empty() && state_ == state::length) {
            length(std::to_integer<std::uint8_t>(part.front()));
            if (error_) {
                return;
            }
            part = part.subspan(1);
        }
        if constexpr (Index) {
            if (state_ != state::length) {
                total_ += (std::min)(length_, part.size());
                if (length_ <= part.size()) {
                    state_ = state::bytes_end;
                }
            }
        } else if (state_ == state::payload && !part.empty()) {
            payload(part);
        }
        if (!error_ && state_ == state::bytes_end) {
            finish_bytes();
        }
    }

    // Drain pending zero-byte transitions before testing for more input.
    void step(byte_view part) {
        if (state_ == state::document_begin) {
            state_ = state::value;
            if constexpr (!Index) {
                emit({event_kind::document_begin});
            }
            return;
        }
        if (state_ == state::bytes_end) {
            return finish_bytes();
        }
        if (state_ == state::document_end) {
            state_ = state::complete;
            if constexpr (!Index) {
                emit({event_kind::document_end, {}, 0, total_});
            }
            return;
        }
        switch (state_) {
            case state::value:
                if constexpr (Index || Structural) {
                    // A single bounded span can carry several complete values.
                    // Let consume() handle the next budget, EOF or framing boundary.
                    auto const end = total_ + part.size();
                    do {
                        begin_value(part);
                        part = part.last(end - total_);
                    } while (!error_ && state_ == state::value && !part.empty());
                    return;
                } else {
                    return begin_value(part);
                }
            case state::integer: return integer(part);
            case state::length: return length(std::to_integer<std::uint8_t>(part.front()));
            case state::payload: return payload(part);
            default: return reject(errc::invalid_state, total_);
        }
    }

    // The input ends inside the root: a final one is truncated there.
    void input_ended() noexcept {
        if (final_) {
            reject(state_ == state::payload ? errc::incomplete_string : errc::incomplete_document,
                   total_);
        }
    }

    // A fragment wholly inside one string cannot end a value. The event
    // readers deliver it at once, with the normal callback, error and budget
    // checks. The index reader always steps.
    [[nodiscard]] bool inside_one_string(byte_view input) const noexcept {
        if constexpr (Index) {
            return false;
        } else {
            return !final_ && state_ == state::payload && !input.empty() &&
                   input.size() < length_ - (total_ - payload_) &&
                   input.size() <= options_.limits.max_document_size - total_;
        }
    }

    // Out of line, so that consume() stays small enough for its callers to
    // inline, as in the approved reference. step() still inlines payload().
    BOOST_NOINLINE void string_fragment(byte_view input) { payload(input); }

    // Pull is a compile-time switch: the legacy readers never test it.
    template <bool Pull = false>
    void consume_steps(byte_view input) {
        while (!error_) {
            if constexpr (Pull) {
                // Suspend between two steps once the receiver holds an event.
                if (handler_.holding()) {
                    break;
                }
            }
            auto const part = input.subspan(total_ - call_start_);
            if (state_ == state::complete) {
                if (!part.empty() && options_.mode == framing::document) {
                    reject(errc::trailing_data, total_);
                }
                break;
            }
            if (state_ == state::document_begin || state_ == state::document_end ||
                state_ == state::bytes_end) {
                step({});
                continue;
            }
            if (part.empty()) {
                input_ended();
                break;
            }
            auto const room = options_.limits.max_document_size - total_;
            if (!room) {
                reject(errc::size_limit_exceeded, total_);
                break;
            }
            step(part.first((std::min)(part.size(), room)));
        }
    }

    // The pull cursor is the only client of the private resumable step.
    template <std::size_t Frames>
    friend class bencode::basic_cursor;

    /** Resume over one complete stable input until the receiver holds one event.

        The same transitions, limits and diagnostics as consume() apply, and
        each step still emits at most one event. The receiver latches each
        event and returns flow::next; the reader suspends between two steps
        instead of asking the receiver to stop, so the receiver contract of
        consume() is unchanged. Every call passes the same input, which is
        final: an empty remainder inside a value is a truncation error.
        @param input The whole root input, starting at the root's first byte.
        @return Bytes accepted so far and whether the root is complete, or
        the sticky first diagnostic.
    */
    [[nodiscard]] result<progress> pull(byte_view input) {
        if (active_) {
            reject(errc::invalid_state, total_);
        }
        if (error_) {
            return *error_;
        }
        active_ = true;
        final_ = true;
        consume_steps<true>(input);
        active_ = false;
        if (error_) {
            return *error_;
        }
        auto const status =
            state_ == state::complete ? parse_status::item_complete : parse_status::need_input;
        return progress{.consumed = total_ - call_start_, .status = status};
    }

public:
    /** A structural reader never retains a pointer into an input fragment. */
    reader(H& h, parse_options opt, parser_workspace work) noexcept
        requires Structural
        : handler_(h), options_(opt), work_(work) {}

    /** Stable readers borrow the complete source to compare dictionary keys. */
    reader(H& h, parse_options opt, parser_workspace work, byte_view source) noexcept
        requires(!Structural)
        : handler_(h), options_(opt), work_(work), source_(source) {}

    /** Resets progress and diagnostics between documents. */
    void reset() noexcept {
        if (active_) {
            return reject(errc::invalid_state, total_);
        }
        state_ = state::document_begin;
        error_.reset();
        depth_ = total_ = call_start_ = tokens_ = start_ = 0;
        final_ = false;
    }

    /** Drives the state machine until completion, error or input exhaustion. */
    [[nodiscard]] result<progress> consume(byte_view input, bool final) {
        if (active_) {
            reject(errc::invalid_state, total_);
        }
        if (error_) {
            return *error_;
        }
        call_start_ = total_;
        if (final_ && !input.empty()) {
            reject(errc::invalid_state, total_);
        }
        if (error_) {
            return *error_;
        }
        active_ = true;
        final_ = final_ || final;
        if (inside_one_string(input)) {
            if constexpr (!Index) {
                string_fragment(input);
            }
        } else {
            consume_steps(input);
        }
        active_ = false;
        if (error_) {
            return *error_;
        }
        auto const status =
            state_ == state::complete ? parse_status::item_complete : parse_status::need_input;
        return progress{.consumed = total_ - call_start_, .status = status};
    }
};

}  // namespace webcpp::data_formats::bencode::detail

#endif
