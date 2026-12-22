// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_WIRE_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_WIRE_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/adapters/record.hpp>
#include <webcpp/data_formats/bencode/cursor.hpp>
#include <webcpp/data_formats/bencode/diagnostic.hpp>
#include <webcpp/data_formats/bencode/encoder.hpp>
#include <webcpp/data_formats/bencode/error.hpp>

#include <webcpp/wire/event.hpp>

#include <boost/assert.hpp>
#include <boost/charconv/from_chars.hpp>
#include <boost/charconv/to_chars.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <system_error>

namespace webcpp::data_formats::bencode::adapters {

/** The Bencode binding of the shared Wire algorithms.

    Pass it to webcpp::wire::typed_reader, wire::output_traversal or
    wire::project to apply the Bencode mapping: integers up to 64 bits and
    std::string leaves, records keyed by byte strings, maps with std::string
    keys, adapters::field_name before wire::field_name, and Bencode error codes.
*/
using detail::wire_binding;

namespace detail {

/** Map one canonical decimal to a Wire integer event, or to a decimal event beyond 64 bits.

    Wire integers hold -1 - argument when negative, so every value in
    [-2^64, 2^64 - 1] is an integer event. Larger magnitudes keep their
    exact spelling in a decimal event that borrows the digits.
    @param digits A canonical signed decimal without markers.
    @return An integer or decimal event with no position.
*/
[[nodiscard]] inline wire::event wire_number(std::string_view digits) noexcept {
    wire::event e{};
    bool const negative = !digits.empty() && digits.front() == '-';
    auto magnitude = digits;
    if (negative) {
        magnitude.remove_prefix(1);
    }
    auto const* const last = magnitude.data() + magnitude.size();
    std::uint64_t value{};
    auto const parsed =
        boost::charconv::from_chars(magnitude.data(), magnitude.data() + magnitude.size(), value);
    e.kind = wire::event_kind::integer;
    if (parsed.ec == std::errc{} && parsed.ptr == last) {
        // Canonical input has no negative zero, so value >= 1 when negative.
        e.negative = negative;
        e.argument = negative ? value - 1 : value;
        return e;
    }
    if (negative && magnitude == "18446744073709551616") {
        e.negative = true;
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        e.argument = (std::numeric_limits<std::uint64_t>::max)();
        return e;
    }
    e.kind = wire::event_kind::decimal;
    e.data = bencode::as_bytes(digits);
    return e;
}

}  // namespace detail

/** Present a native cursor as a webcpp::wire::event_cursor.

    The adapter is thin: it borrows a basic_cursor and turns its native
    events into generic events on demand, without copying payloads or
    allocating. The mapping is fixed:
    - dictionary_begin and dictionary_end are begin_map and end_map,
      array_begin and array_end are begin_array and end_array, and none of
      them carries a count;
    - a key is a bytes event at position key;
    - bytes_begin through bytes_end is one bytes event whose data is the
      whole payload and whose count is its length;
    - integer_begin through integer_end is one integer event when the value
      fits a Wire integer, otherwise one decimal event with the exact spelling;
    - document_begin and document_end produce nothing; each root value sits
      at position root and depth zero.
    No event is partial. Offsets and payloads are those of the native events.

    Generic events carry no length spelling, so the adapter accepts only
    canonical lengths. A key or byte string whose length has a redundant
    leading zero, which only a cursor with parsing_mode::inspect accepts,
    fails with non_canonical_encoding at the start of that string, like a
    strict reader. Nothing noncanonical reaches a typed reader or an
    encoder, so a forwarded copy never normalizes the input silently.

    Normal exhaustion and the native failure with its Bencode error code are
    the native cursor's. Every failure is sticky. The native cursor must
    stay alive and must not be moved. It may be stepped directly only
    before the adapter is constructed: once the adapter is in use, a direct
    step makes the next call of next() or skip() fail with invalid_state.
    To hand over after stepping the native cursor, construct a new adapter,
    which starts at the native current event.
    @tparam Frames Inline nesting slots of the native cursor.
*/
template <std::size_t Frames>
class wire_cursor {
    using code = boost::system::error_code;

    basic_cursor<Frames>* in_;
    wire::event current_{};
    std::optional<diagnostic> failure_;
    // The native event behind current_, to detect a direct step.
    std::size_t native_end_{};
    event_kind native_type_{};
    bool done_{};

    void reject(errc why, std::size_t offset) noexcept {
        failure_ = fail(why, offset);
        failure_->consumed = offset;
        done_ = true;
    }

    // The native cursor left the event that current_ translates.
    [[nodiscard]] bool moved() const noexcept {
        return in_->done() || in_->consumed() != native_end_ || in_->current().type != native_type_;
    }

    void place(wire::event& e) const noexcept {
        auto const& in = *in_;
        e.depth = static_cast<std::uint32_t>(in.depth());
        if (in.depth() == 0) {
            e.where = wire::position::root;
        } else if (in.parent() == kind::object) {
            e.where = wire::position::value;
        } else {
            e.where = wire::position::element;
        }
    }

    void structure(wire::event_kind type) noexcept {
        current_ = {};
        current_.kind = type;
        current_.offset = in_->current().begin;
        place(current_);
    }

    // Collect a scalar from its end event: the stable input holds the payload.
    void scalar() noexcept {
        auto const& e = in_->current();
        auto const input = in_->input();
        if (e.type == event_kind::integer_end) {
            auto const digits = input.subspan(e.payload, e.end - 1 - e.payload);
            current_ = detail::wire_number(as_text(digits));
        } else {
            current_ = wire::make_bytes(input.subspan(e.payload, e.count));
        }
        current_.offset = e.begin;
        place(current_);
    }

    void fill(code& ec) noexcept {
        translate();
        ec = error();
        if (!done_) {
            native_end_ = in_->consumed();
            native_type_ = in_->current().type;
        }
    }

    void translate() noexcept {
        auto& in = *in_;
        code ec;
        for (;;) {
            if (in.done()) {
                done_ = true;
                return;
            }
            // Every event of a key or byte string carries the length flag.
            if (in.current().nonminimal) {
                return reject(errc::non_canonical_encoding, in.current().begin);
            }
            switch (in.current().type) {
                case event_kind::document_begin:
                case event_kind::document_end:
                case event_kind::integer_begin:
                case event_kind::integer_part:
                case event_kind::bytes_begin:
                case event_kind::bytes_part: in.next(ec); continue;
                case event_kind::integer_end:
                case event_kind::bytes_end: return scalar();
                case event_kind::array_begin: return structure(wire::event_kind::begin_array);
                case event_kind::array_end: return structure(wire::event_kind::end_array);
                case event_kind::dictionary_begin: return structure(wire::event_kind::begin_map);
                case event_kind::dictionary_end: return structure(wire::event_kind::end_map);
                case event_kind::key: {
                    auto const& e = in.current();
                    current_ = wire::make_bytes(e.data);
                    current_.offset = e.begin;
                    current_.depth = static_cast<std::uint32_t>(in.depth());
                    current_.where = wire::position::key;
                    return;
                }
            }
        }
    }

public:
    /** Start at the native cursor's current event and report a failure.
        @param in Native cursor kept alive and in place while the adapter is used.
        @param ec Cleared on success, otherwise the failure.
    */
    wire_cursor(basic_cursor<Frames>& in, code& ec) noexcept : in_(&in) { fill(ec); }

    /** Start at the native cursor's current event; a failure is kept in error().
        @param in Native cursor kept alive and in place while the adapter is used.
    */
    explicit wire_cursor(basic_cursor<Frames>& in) noexcept : in_(&in) {
        code ec;
        fill(ec);
    }

    /** Check whether no event is available.
        @return True after the last value event or after a failure.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** Inspect the current generic event.
        @return The event, valid until next() or skip(); payloads borrow the input.
        @pre !done()
    */
    [[nodiscard]] wire::event const& current() const noexcept {
        BOOST_ASSERT(!done_);
        return current_;
    }

    /** Advance by one generic event.
        @param ec Cleared on success or normal exhaustion, otherwise the sticky failure.
    */
    void next(code& ec) noexcept {
        if (!done_ && moved()) {
            reject(errc::invalid_state, in_->consumed());
        }
        if (done_) {
            ec = error();
            return;
        }
        in_->next(ec);
        fill(ec);
    }

    /** Consume the container opened by the current event, or advance past a scalar or key.
        @param ec Cleared on success or normal exhaustion, otherwise the sticky failure.
    */
    void skip(code& ec) noexcept {
        if (!done_ && moved()) {
            reject(errc::invalid_state, in_->consumed());
        }
        if (done_) {
            ec = error();
            return;
        }
        if (current_.kind == wire::event_kind::begin_array ||
            current_.kind == wire::event_kind::begin_map) {
            in_->skip(ec);
        } else {
            in_->next(ec);
        }
        fill(ec);
    }

    /** Inspect the stored failure.
        @return The adapter's own failure, otherwise the native cursor's, or success.
    */
    [[nodiscard]] code error() const noexcept {
        return failure_ ? make_error_code(failure_->code) : in_->last_error();
    }

    /** Inspect the stored failure with its location.

        The adapter's own failures are non_canonical_encoding at the start of
        a string with a redundant length zero and invalid_state at the native
        position after a direct step; their consumed count equals the offset.
        @return The adapter's own failure, otherwise the native cursor's diagnostic, or nothing.
    */
    [[nodiscard]] std::optional<diagnostic> failure() const noexcept {
        return failure_ ? failure_ : in_->failure();
    }
};

/** Write generic events into a push encoder, for webcpp::wire::forward.

    The writer declares only what Bencode represents exactly: begin_array,
    end_array, begin_map and end_map with any count, integer for every Wire
    integer, decimal for an exact spelling, bytes, and text. A byte string
    becomes a key whenever the encoder expects one, so a forwarded map keeps
    its keys. Text is written as a byte string of the same octets, because
    Bencode has a single string kind: the text and bytes distinction does not
    survive a round trip. Null, undefined, booleans, floating values, tags,
    extensions and native values are refused by wire::forward with
    unsupported_value, and so are fragments. The encoder still checks key
    order, balance, budgets and decimal spelling, and keeps its first failure.
    @tparam Sink A push sink of the encoder.
    @tparam Capacity Nesting capacity of the encoder.
*/
template <class Sink, std::size_t Capacity = 64>
    requires byte_sink_for<Sink>
class event_writer {
    encoder<Sink, Capacity>* out_;

public:
    /** Borrow a push encoder.
        @param out Encoder kept alive while events are written.
    */
    explicit event_writer(encoder<Sink, Capacity>& out) noexcept : out_(&out) {}

    /** Open a list; Bencode needs no count.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> begin_array(std::optional<std::uint64_t> /*count*/) {
        return out_->begin_array();
    }

    /** Close a list.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> end_array() { return out_->end_array(); }

    /** Open a dictionary; Bencode needs no count.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> begin_map(std::optional<std::uint64_t> /*count*/) {
        return out_->begin_object();
    }

    /** Close a dictionary.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> end_map() { return out_->end_object(); }

    /** Write -1 - argument when negative, else argument, exactly.
        @param negative Wire integer sign.
        @param argument Wire integer argument.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> integer(bool negative, std::uint64_t argument) {
        if (!negative) {
            return out_->integer(argument);
        }
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (argument <= static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
            return out_->integer(-static_cast<std::int64_t>(argument) - 1);
        }
        // The magnitude argument + 1 lies in (2^63, 2^64] and may not fit 64 bits.
        std::array<char, 22> digits{'-'};
        std::string_view spelling;
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (argument == (std::numeric_limits<std::uint64_t>::max)()) {
            spelling = "-18446744073709551616";
        } else {
            auto const end = boost::charconv::to_chars(digits.data() + 1,
                                                       digits.data() + digits.size(), argument + 1);
            spelling =
                std::string_view(digits.data(), static_cast<std::size_t>(end.ptr - digits.data()));
        }
        return out_->integer(spelling);
    }

    /** Write an exact decimal spelling; the encoder rejects a noncanonical one.
        @param digits Signed decimal without markers.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> decimal(std::string_view digits) { return out_->integer(digits); }

    /** Write a key when the encoder expects one, otherwise a byte string.
        @param payload Octets.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> bytes(byte_view payload) {
        return out_->expects_key() ? out_->key(payload) : out_->bytes(payload);
    }

    /** Write text as the byte string of its octets.
        @param text Characters, written without validation or transcoding.
        @return The encoder's result.
    */
    [[nodiscard]] result<void> text(std::string_view text) {
        return bytes(bencode::as_bytes(text));
    }

    /** Report a refused operation in the Bencode domain.
        @param r A failed result of this writer.
        @return The Bencode error code.
    */
    [[nodiscard]] static boost::system::error_code error_of(result<void> const& r) noexcept {
        return make_error_code(r.error().code);
    }
};

}  // namespace webcpp::data_formats::bencode::adapters

#endif  // WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_WIRE_HPP
