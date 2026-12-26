// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_DETAIL_MACHINE_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_DETAIL_MACHINE_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/number.hpp>
#include <webcpp/data_formats/ubjson/detail/utf8.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>
#include <webcpp/data_formats/ubjson/workspace.hpp>

#include <boost/config.hpp>
#include <boost/container/small_vector.hpp>
#include <boost/system/error_code.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>

namespace webcpp::data_formats::ubjson::detail {

/** Read an unaligned big-endian field of a known width. */
template <class T>
[[nodiscard]] inline T read_field(std::byte const* p) noexcept {
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        bits = (bits << 8U) | std::to_integer<std::uint8_t>(p[i]);
    }
    return static_cast<T>(bits);
}

/** Decode a big-endian integer payload.
    @param m An integer marker.
    @param p Its payload_size(m) bytes.
    @return The exact value; U is unsigned, the others two's complement.
*/
[[nodiscard]] inline std::int64_t decode_integer(marker m, std::byte const* p) noexcept {
    switch (m) {
        case marker::int8: return read_field<std::int8_t>(p);
        case marker::uint8: return read_field<std::uint8_t>(p);
        case marker::int16: return read_field<std::int16_t>(p);
        case marker::int32: return read_field<std::int32_t>(p);
        default: return read_field<std::int64_t>(p);
    }
}

/** Decode the raw bits of a big-endian IEEE payload.
    @param m d or D.
    @param p Its 4 or 8 bytes.
    @return The bits, in the low 32 bits for d.
*/
[[nodiscard]] inline std::uint64_t decode_bits(marker m, std::byte const* p) noexcept {
    return m == marker::float32 ? read_field<std::uint32_t>(p) : read_field<std::uint64_t>(p);
}

/** The single resumable token recognizer of UBJSON Draft 12.

    Every input path (push parser, pull cursor, index builder) steps this
    machine. Each call examines input from the saved state and returns after
    at most one event, reporting the bytes it consumed. Input may be split at
    any byte. When `final` is false and the input ends inside a value, the
    machine consumes what it can and asks for more; string, key and number
    payloads are then delivered as partial fragments. When `final` is true a
    truncated value is an error, so fragments never occur.

    One machine reads one root. Every limit is checked with overflow-safe
    arithmetic before any advance or allocation. Payload bytes are never
    scanned for markers: a payload is consumed by its declared length only.
*/
class machine {
public:
    /** Outcome of one call. */
    enum class status : std::uint8_t {
        /** One event is available through current(). */
        event,
        /** Every byte was consumed; supply more, or the end of input. */
        need_input,
        /** The root is complete; nothing was consumed. */
        complete,
        /** The machine failed; see error() and error_offset(). */
        failed,
    };

    /** Result of one call. */
    struct step {
        /** Bytes consumed from the argument. */
        std::size_t consumed{};
        /** Why the call returned. */
        status result{};
    };

private:
    enum class state : std::uint8_t {
        slot,
        fixed_payload,
        length_marker,
        length_payload,
        text,
        header,
        header_type,
        header_count,
        count_marker,
        finished,
        failed,
    };
    enum class purpose : std::uint8_t { string, number, key, count };

    using frames_type = boost::container::small_vector<parser_frame, 16>;

    limits limits_;
    std::span<parser_frame> fixed_;
    bool use_fixed_{};
    frames_type owned_;
    std::size_t depth_{};
    state state_{state::slot};
    purpose purpose_{};
    bool started_{};
    bool collapse_{};

    marker marker_{};
    marker length_marker_{};
    bool typed_{};
    wire::position where_{};
    std::size_t begin_{};
    std::size_t length_at_{};
    std::size_t payload_at_{};
    std::uint64_t remaining_{};
    std::uint64_t length_{};
    std::array<std::byte, 8> scratch_{};
    std::size_t need_{};
    std::size_t have_{};
    utf8_state utf8_;
    number_grammar number_;

    std::size_t total_{};
    std::size_t root_{};
    std::size_t values_{};

    std::byte const* in_{};
    std::size_t size_{};
    std::size_t pos_{};
    bool final_{};
    bool clamped_{};

    event event_{};
    boost::system::error_code error_{};
    std::size_t error_offset_{};

    using outcome = std::optional<step>;

    parser_frame* frames() noexcept { return use_fixed_ ? fixed_.data() : owned_.data(); }

    parser_frame& top() noexcept { return frames()[depth_ - 1]; }

    [[nodiscard]] std::size_t avail() const noexcept { return size_ - pos_; }

    [[nodiscard]] std::size_t budget() const noexcept {
        auto const used = total_ - root_;
        return limits_.max_document_size > used ? limits_.max_document_size - used : 0;
    }

    [[nodiscard]] marker peek() const noexcept {
        return static_cast<marker>(std::to_integer<std::uint8_t>(in_[pos_]));
    }

    void take(std::size_t n) noexcept {
        pos_ += n;
        total_ += n;
    }

    step fail(errc code, std::size_t at) noexcept {
        error_ = make_error_code(code);
        error_offset_ = at;
        state_ = state::failed;
        return {.consumed = pos_, .result = status::failed};
    }

    step emit() noexcept { return {.consumed = pos_, .result = status::event}; }

    /** The input ran out: ask for more, or fail when no more will come. */
    step starve() noexcept {
        if (clamped_) {
            return fail(errc::document_limit_exceeded, total_);
        }
        if (final_ && (started_ || state_ != state::slot)) {
            return fail(errc::incomplete, total_);
        }
        return {.consumed = pos_, .result = status::need_input};
    }

    [[nodiscard]] wire::position slot_position() noexcept {
        if (depth_ == 0) {
            return wire::position::root;
        }
        auto const& f = top();
        if (f.kind == marker::array_begin) {
            return wire::position::element;
        }
        return f.awaiting_value ? wire::position::value : wire::position::key;
    }

    event& prepare(event_kind k) noexcept {
        event_ = {};
        event_.kind = k;
        event_.type = marker_;
        event_.typed = typed_;
        event_.where = where_;
        event_.depth = static_cast<std::uint32_t>(depth_);
        event_.begin = begin_;
        event_.payload = payload_at_;
        event_.end = total_;
        return event_;
    }

    /** Charge values against the root budget. */
    bool charge(std::uint64_t n) noexcept {
        if (n > limits_.max_values - values_) {
            return false;
        }
        values_ += static_cast<std::size_t>(n);
        return true;
    }

    void complete_value() noexcept {
        if (depth_ == 0) {
            state_ = state::finished;
            return;
        }
        auto& f = top();
        f.awaiting_value = false;
        ++f.count;
        if (f.counted) {
            --f.remaining;
        }
        state_ = state::slot;
    }

    outcome noop() noexcept {
        where_ = slot_position();
        marker_ = marker::noop;
        typed_ = false;
        begin_ = payload_at_ = total_;
        take(1);
        prepare(event_kind::noop);
        return emit();
    }

    /** Admit one more element or pair of an unsized container. */
    outcome admit(parser_frame const& f, std::uint64_t charge_count) noexcept {
        if (f.count >= limits_.max_container_elements) {
            return fail(errc::element_limit_exceeded, total_);
        }
        if (!charge(charge_count)) {
            return fail(errc::value_limit_exceeded, total_);
        }
        return std::nullopt;
    }

    outcome slot() {
        if (depth_ == 0) {
            return root_slot();
        }
        auto& f = top();
        if (f.counted && f.remaining == 0) {
            return close();
        }
        bool const object = f.kind == marker::object_begin;
        if (f.type != marker::none) {
            return typed_slot(f, object);
        }
        if (avail() == 0) {
            return starve();
        }
        auto const b = peek();
        if (b == marker::noop) {
            return noop();
        }
        return object ? member_slot(f, b) : element_slot(f, b);
    }

    /** The root position: no-op bytes, then one value. */
    outcome root_slot() {
        if (avail() == 0) {
            return starve();
        }
        auto const b = peek();
        if (b == marker::noop) {
            return noop();
        }
        started_ = true;
        if (!charge(1)) {
            return fail(errc::value_limit_exceeded, total_);
        }
        return start_value(b, false, wire::position::root);
    }

    /** The marker b in an untyped array: its end, or the next element. */
    outcome element_slot(parser_frame const& f, marker b) {
        if (b == marker::array_end) {
            if (f.counted) {
                return fail(errc::unexpected_close, total_);
            }
            take(1);
            return close();
        }
        if (!f.counted) {
            if (auto r = admit(f, 1)) {
                return r;
            }
        }
        return start_value(b, false, wire::position::element);
    }

    /** The marker b in an untyped object: its end, a key, or the value after a key. */
    outcome member_slot(parser_frame const& f, marker b) {
        if (f.awaiting_value) {
            if (b == marker::object_end) {
                return fail(errc::missing_value, total_);
            }
            if (b == marker::array_end) {
                return fail(errc::unexpected_close, total_);
            }
            return start_value(b, false, wire::position::value);
        }
        if (b == marker::object_end && !f.counted) {
            take(1);
            return close();
        }
        if (b == marker::object_end || b == marker::array_end) {
            return fail(errc::unexpected_close, total_);
        }
        if (!is_integer_marker(b)) {
            return fail(errc::key_expected, total_);
        }
        if (!f.counted) {
            if (auto r = admit(f, 2)) {
                return r;
            }
        }
        return start_key(b);
    }

    outcome typed_slot(parser_frame& f, bool object) {
        if (object) {
            return typed_member_slot(f);
        }
        // Keep the next run eligible for bulk input after a split at a byte boundary.
        if (f.type == marker::uint8 && avail() == 0) {
            return starve();
        }
        if (collapse_ && payload_size(f.type) != variable_size) {
            if (auto r = collapse(f)) {
                return r;
            }
        }
        return start_value(f.type, true, wire::position::element);
    }

    /** A typed object: a key, or the value of the declared type after it. */
    outcome typed_member_slot(parser_frame const& f) {
        if (f.awaiting_value) {
            return start_value(f.type, true, wire::position::value);
        }
        if (avail() == 0) {
            return starve();
        }
        auto const b = peek();
        if (!is_integer_marker(b)) {
            return fail(errc::key_expected, total_);
        }
        return start_key(b);
    }

    /** Consume the whole fixed-size elements of a typed array in bulk.
        @return The step that ends the container or asks for input, or
        nothing when the next element, split or absent, takes the normal path.
    */
    outcome collapse(parser_frame& f) noexcept {
        auto const size = payload_size(f.type);
        std::uint64_t k = f.remaining;
        if (size != 0u) {
            k = (std::min<std::uint64_t>)(k, avail() / size);
        }
        if (k != 0u) {
            auto const bytes = static_cast<std::size_t>(k) * size;
            if (f.type == marker::character) {
                for (std::size_t i = 0; i < bytes; ++i) {
                    if (std::to_integer<std::uint8_t>(in_[pos_ + i]) > 127) {
                        return fail(errc::invalid_char, total_ + i);
                    }
                }
            }
            take(bytes);
            f.count += k;
            f.remaining -= k;
            if (f.remaining == 0) {
                return close();
            }
        }
        if (avail() == 0) {
            return starve();
        }
        return std::nullopt;
    }

    outcome start_key(marker m) noexcept {
        where_ = wire::position::key;
        marker_ = marker::string;
        typed_ = true;
        begin_ = total_;
        return start_length(m, purpose::key);
    }

    BOOST_FORCEINLINE outcome start_value(marker m, bool typed, wire::position where) {
        if (!typed && !is_value_marker(m)) {
            if (m == marker::array_end || m == marker::object_end) {
                return fail(errc::unexpected_close, total_);
            }
            return fail(errc::invalid_marker, total_);
        }
        marker_ = m;
        typed_ = typed;
        where_ = where;
        begin_ = total_;
        if (!typed) {
            take(1);
        }
        payload_at_ = total_;
        switch (m) {
            case marker::null:
                prepare(event_kind::null);
                complete_value();
                return emit();
            case marker::boolean_true:
            case marker::boolean_false:
                prepare(event_kind::boolean).integer = m == marker::boolean_true ? 1 : 0;
                complete_value();
                return emit();
            case marker::string:
            case marker::high_precision:
                purpose_ = m == marker::string ? purpose::string : purpose::number;
                state_ = state::length_marker;
                return length_marker();
            case marker::array_begin:
            case marker::object_begin: return open(m);
            default:
                need_ = payload_size(m);
                have_ = 0;
                state_ = state::fixed_payload;
                return fixed_payload();
        }
    }

    /** Borrow contiguous fields and copy only fields split between writes. */
    byte_view take_field() noexcept {
        if (have_ == 0 && avail() >= need_) {
            byte_view const data(in_ + pos_, need_);
            take(need_);
            return data;
        }
        auto const n = (std::min)(need_ - have_, avail());
        if (n != 0u) {
            std::memcpy(scratch_.data() + have_, in_ + pos_, n);
        }
        take(n);
        have_ += n;
        return have_ == need_ ? byte_view(scratch_.data(), need_) : byte_view{};
    }

    BOOST_FORCEINLINE outcome fixed_payload() noexcept {
        auto const data = take_field();
        if (data.empty()) {
            return starve();
        }
        if (marker_ == marker::float32 || marker_ == marker::float64) {
            prepare(event_kind::floating).bits = decode_bits(marker_, data.data());
        } else if (marker_ == marker::character) {
            auto const c = std::to_integer<std::uint8_t>(data[0]);
            if (c > 127) {
                return fail(errc::invalid_char, payload_at_);
            }
            prepare(event_kind::character).integer = c;
        } else {
            prepare(event_kind::integer).integer = decode_integer(marker_, data.data());
        }
        event_.data = data;
        complete_value();
        return emit();
    }

    outcome length_marker() noexcept {
        if (avail() == 0) {
            return starve();
        }
        auto const m = peek();
        if (!is_integer_marker(m)) {
            return fail(errc::invalid_length, total_);
        }
        return start_length(m, purpose_);
    }

    /** The integer marker is known and the current byte still names it. */
    outcome start_length(marker m, purpose why) noexcept {
        length_at_ = total_;
        take(1);
        purpose_ = why;
        if (m == marker::uint8 && avail() != 0) {
            auto const size = std::to_integer<std::uint8_t>(in_[pos_]);
            take(1);
            return finish_length(size);
        }
        length_marker_ = m;
        need_ = payload_size(m);
        have_ = 0;
        state_ = state::length_payload;
        return length_payload();
    }

    outcome length_payload() noexcept {
        auto const data = take_field();
        if (data.empty()) {
            return starve();
        }
        return finish_length(decode_integer(length_marker_, data.data()));
    }

    outcome finish_length(std::int64_t v) noexcept {
        if (v < 0) {
            return fail(errc::negative_length, length_at_);
        }
        auto const n = static_cast<std::uint64_t>(v);
        if (purpose_ == purpose::count) {
            return counted(n);
        }
        auto const limit =
            purpose_ == purpose::number ? limits_.max_number_size : limits_.max_string_size;
        if (n > limit) {
            return fail(errc::size_limit_exceeded, length_at_);
        }
        length_ = remaining_ = n;
        payload_at_ = total_;
        state_ = state::text;
        if (purpose_ == purpose::number) {
            if (n == 0) {
                return fail(errc::invalid_number, payload_at_);
            }
            number_.reset();
            return text();
        }
        utf8_.reset();
        if (n == 0) {
            return text_event({}, true);
        }
        return text();
    }

    outcome text_event(byte_view part, bool last) noexcept {
        auto k = event_kind::string;
        if (purpose_ == purpose::key) {
            k = event_kind::key;
        } else if (purpose_ == purpose::number) {
            k = event_kind::high_precision;
        }
        auto& e = prepare(k);
        e.data = part;
        e.partial = !last;
        e.length = length_;
        if (last) {
            e.integral = purpose_ == purpose::number && number_.integral();
            if (purpose_ == purpose::key) {
                top().awaiting_value = true;
                state_ = state::slot;
            } else {
                complete_value();
            }
        }
        return emit();
    }

    outcome text() noexcept {
        auto const n = static_cast<std::size_t>((std::min<std::uint64_t>)(remaining_, avail()));
        // When no more input can come, the available bytes are still checked and
        // consumed first, so the outcome does not depend on how input was split.
        bool const truncated = remaining_ > avail() && (clamped_ || final_);
        if (n == 0 && !truncated) {
            return starve();
        }
        byte_view const part(in_ + pos_, n);
        bool const number = purpose_ == purpose::number;
        auto const bad = number ? number_.feed(part) : utf8_.feed(part);
        if (bad != no_error) {
            // The valid prefix counts as consumed, as it would in smaller writes.
            take(bad);
            return fail(number ? errc::invalid_number : errc::invalid_utf8, total_);
        }
        take(n);
        remaining_ -= n;
        if (truncated) {
            return starve();
        }
        bool const last = remaining_ == 0;
        if (last) {
            if (number && !number_.accepting()) {
                return fail(errc::invalid_number, total_);
            }
            if (!number && !utf8_.complete()) {
                return fail(errc::invalid_utf8, total_ - utf8_.pending());
            }
        }
        return text_event(part, last);
    }

    outcome open(marker m) {
        if (depth_ >= limits_.max_depth) {
            return fail(errc::depth_limit_exceeded, begin_);
        }
        if (use_fixed_) {
            if (depth_ == fixed_.size()) {
                return fail(errc::workspace_exhausted, begin_);
            }
        } else if (depth_ == owned_.size()) {
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
            try {
#endif
                owned_.emplace_back();
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
            } catch (std::bad_alloc const&) {
                return fail(errc::allocation_failure, begin_);
            }
#endif
        }
        auto& f = frames()[depth_++];
        f = {};
        f.kind = m;
        f.begin = begin_;
        f.typed = typed_;
        f.where = where_;
        state_ = state::header;
        return std::nullopt;
    }

    outcome header() noexcept {
        if (avail() == 0) {
            return starve();
        }
        auto const b = peek();
        if (b == marker::type) {
            take(1);
            state_ = state::header_type;
            return std::nullopt;
        }
        if (b == marker::count) {
            take(1);
            state_ = state::count_marker;
            return std::nullopt;
        }
        return begin_container();
    }

    outcome header_type() noexcept {
        if (avail() == 0) {
            return starve();
        }
        auto const t = peek();
        if (!is_value_marker(t)) {
            return fail(errc::invalid_container_type, total_);
        }
        top().type = t;
        take(1);
        state_ = state::header_count;
        return std::nullopt;
    }

    outcome header_count() noexcept {
        if (avail() == 0) {
            return starve();
        }
        if (peek() != marker::count) {
            return fail(errc::missing_count, total_);
        }
        take(1);
        state_ = state::count_marker;
        return std::nullopt;
    }

    outcome count_marker() noexcept {
        if (avail() == 0) {
            return starve();
        }
        auto const m = peek();
        if (!is_integer_marker(m)) {
            return fail(errc::invalid_length, total_);
        }
        return start_length(m, purpose::count);
    }

    outcome counted(std::uint64_t n) noexcept {
        auto& f = top();
        if (n > limits_.max_container_elements) {
            return fail(errc::element_limit_exceeded, length_at_);
        }
        bool const object = f.kind == marker::object_begin;
        if (n > (limits_.max_values - values_) / (object ? 2 : 1)) {
            return fail(errc::value_limit_exceeded, length_at_);
        }
        values_ += static_cast<std::size_t>(n) * (object ? 2 : 1);
        // No check against the remaining input: diagnostics must not depend on
        // how the input is split. A short input fails at its first missing byte.
        f.counted = true;
        f.remaining = n;
        return begin_container();
    }

    outcome begin_container() noexcept {
        auto const& f = top();
        marker_ = f.kind;
        typed_ = f.typed;
        where_ = f.where;
        begin_ = f.begin;
        payload_at_ = total_;
        auto& e = prepare(f.kind == marker::array_begin ? event_kind::array_begin
                                                        : event_kind::object_begin);
        e.depth = static_cast<std::uint32_t>(depth_ - 1);
        e.element_type = f.type;
        e.counted = f.counted;
        e.length = f.remaining;
        state_ = state::slot;
        return emit();
    }

    outcome close() noexcept {
        auto const f = top();
        --depth_;
        bool const array = f.kind == marker::array_begin;
        marker_ = array ? marker::array_end : marker::object_end;
        typed_ = f.typed;
        where_ = f.where;
        begin_ = f.begin;
        payload_at_ = total_;
        auto& e = prepare(array ? event_kind::array_end : event_kind::object_end);
        e.element_type = f.type;
        e.counted = f.counted;
        e.length = f.count;
        complete_value();
        return emit();
    }

    void bind(byte_view input, bool final) noexcept {
        auto const remaining = budget();
        clamped_ = input.size() > remaining;
        in_ = input.data();
        size_ = clamped_ ? remaining : input.size();
        pos_ = 0;
        final_ = final;
    }

    step run() {
        for (;;) {
            outcome r;
            switch (state_) {
                case state::slot: r = slot(); break;
                case state::fixed_payload: r = fixed_payload(); break;
                case state::length_marker: r = length_marker(); break;
                case state::length_payload: r = length_payload(); break;
                case state::text: r = text(); break;
                case state::header: r = header(); break;
                case state::header_type: r = header_type(); break;
                case state::header_count: r = header_count(); break;
                case state::count_marker: r = count_marker(); break;
                case state::finished: return {.consumed = pos_, .result = status::complete};
                case state::failed: return {.consumed = pos_, .result = status::failed};
            }
            if (r) {
                return *r;
            }
        }
    }

public:
    /** Bind budgets and optional caller nesting storage.
        @param bounds Budgets of each root.
        @param work Caller frames; when engaged, nesting never allocates.
    */
    explicit machine(limits const& bounds, std::optional<parser_workspace> work = {}) noexcept
        : limits_(bounds) {
        if (work) {
            fixed_ = work->frames;
            use_fixed_ = true;
        }
    }

    /** Attach one stable final span and apply its document budget once. */
    machine(byte_view input, limits const& bounds) noexcept : machine(bounds) { bind(input, true); }

    /** Continue on the attached span without replacing the input after each event. */
    status next() { return run().result; }

    /** Consume the available octets of the attached span, respecting the charged count. */
    byte_view take_bytes() noexcept {
        auto const n = take_bytes(avail());
        if (n == 0) {
            return {};
        }
        byte_view const run(in_ + pos_, n);
        pos_ += n;
        return run;
    }

    /** Consume a prefix of a counted uint8 array as one run.

        The header already charged every element. Only actual input contributes
        bytes, and next() still reports truncation, budget errors and the end.
    */
    std::size_t take_bytes(std::size_t available) noexcept {
        if (state_ != state::slot || depth_ == 0) {
            return 0;
        }
        auto& f = top();
        if (f.kind != marker::array_begin || f.type != marker::uint8 || !f.counted) {
            return 0;
        }
        auto const n =
            static_cast<std::size_t>(std::min<std::uint64_t>({f.remaining, available, budget()}));
        f.remaining -= n;
        f.count += n;
        total_ += n;
        return n;
    }

    /** Examine input from the saved state and stop after at most one event.
        @param input Bytes following everything consumed so far.
        @param final True when no byte follows input.
        @return Consumed bytes and the reason for returning.
    */
    step next(byte_view input, bool final) {
        if (state_ == state::failed) {
            return {.consumed = 0, .result = status::failed};
        }
        if (state_ == state::finished) {
            return {.consumed = 0, .result = status::complete};
        }
        bind(input, final);
        return run();
    }

    /** The last event; valid until the next call. */
    [[nodiscard]] event const& current() const noexcept { return event_; }

    /** Whether the root is complete. */
    [[nodiscard]] bool done() const noexcept { return state_ == state::finished; }

    /** Whether no byte of a root was consumed, apart from no-op bytes. */
    [[nodiscard]] bool idle() const noexcept { return !started_ && state_ == state::slot; }

    /** Whether the machine failed. */
    [[nodiscard]] bool failed() const noexcept { return state_ == state::failed; }

    /** The failure, or success. */
    [[nodiscard]] boost::system::error_code error() const noexcept { return error_; }

    /** Absolute offset of the failure. */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Absolute offset of the next byte. */
    [[nodiscard]] std::size_t offset() const noexcept { return total_; }

    /** Number of open containers. */
    [[nodiscard]] std::size_t depth() const noexcept { return depth_; }

    /** Consume the elements of optimized fixed-size scalar arrays without events.

        Index builders and subtree skips use this; the array's end event and
        its element count still arrive.
        @param on True to collapse.
    */
    void collapse(bool on) noexcept { collapse_ = on; }

    /** Read a new root after the current one, keeping absolute offsets. */
    void restart() noexcept {
        depth_ = 0;
        state_ = state::slot;
        started_ = false;
        root_ = total_;
        values_ = 0;
        error_.clear();
        error_offset_ = 0;
    }

    /** Forget everything; the next byte has offset zero. Storage is kept. */
    void reset() noexcept {
        total_ = 0;
        restart();
    }
};

/** Count the no-op bytes at the start of a span.
    @param input Bytes after a complete root.
    @return The length of the leading run of N bytes.
*/
[[nodiscard]] inline std::size_t leading_noops(byte_view input) noexcept {
    std::size_t n = 0;
    while (n < input.size() && input[n] == static_cast<std::byte>(marker::noop)) {
        ++n;
    }
    return n;
}

}  // namespace webcpp::data_formats::ubjson::detail

#endif  // WEBCPP_DATA_FORMATS_UBJSON_DETAIL_MACHINE_HPP
