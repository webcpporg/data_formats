// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_MACHINE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_MACHINE_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/header.hpp>
#include <webcpp/data_formats/cbor/detail/profile.hpp>
#include <webcpp/data_formats/cbor/detail/utf8.hpp>
#include <webcpp/data_formats/cbor/events.hpp>

#include <boost/config.hpp>
#include <boost/container/static_vector.hpp>

#include <algorithm>
#include <array>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::cbor::detail {

/** Bounded event recognition for both push and pull.
    Only partial heads and UTF-8 state survive a transport boundary.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class machine {
    /** The next event-producing state. */
    enum class phase {
        document_begin,
        header,
        chunk_begin,
        payload,
        chunk_end,
        string_end,
        document_end,
        complete,
        text_error,
    };

    /** Explicit bounded container or string state. */
    struct frame {
        /** Array, map, text or bytes major type. */
        std::uint8_t major{};
        /** Whether the outer value has indefinite length. */
        bool indefinite{};
        /** Declared element, pair or byte count. */
        std::uint64_t declared{};
        /** Observed elements, complete pairs or payload bytes. */
        std::uint64_t observed{};
        /** Whether a map key is waiting for its value. */
        bool value_pending{};
        /** Tagged outer item start. */
        std::size_t item_start{};
        /** Current logical/encoded chunk header. */
        std::size_t chunk_start{};
        /** Current chunk's declared payload bytes. */
        std::uint64_t chunk_declared{};
        /** Remaining payload bytes in the current chunk. */
        std::uint64_t chunk_remaining{};
        /** Current encoded chunk position. */
        std::uint64_t chunk_index{};
        /** Incremental UTF-8 validity for this chunk alone. */
        detail::utf8_state utf8{};

        /** Identifies the actual encoded item affected by a payload failure. */
        [[nodiscard]] std::size_t payload_item_offset() const noexcept {
            return indefinite ? chunk_start : item_start;
        }
    };

    /** Runtime limits that never exceed fixed capacities. */
    read_options options_;
    /** State after the last accepted event. */
    phase phase_ = phase::document_begin;
    /** Only open frames are constructed. A string may occupy the final slot at max_depth. */
    boost::container::static_vector<frame, Traits::max_depth + 1> stack_;
    /** Cumulative consumed physical bytes. */
    std::size_t offset_{};
    /** Physical location of the first byte of the current root. */
    std::size_t root_origin_{};
    /** Work counter charged once when each header starts. */
    detail::traversal_state work_{};
    /** At most one wire header is retained between writes. */
    std::array<std::uint8_t, 9> header_bytes_{};
    /** Retained header bytes. */
    std::size_t header_used_{};
    /** Required bytes for the current wire header. */
    std::size_t header_needed_{};
    /** Current physical header start. */
    std::size_t header_start_{};
    /** Current item's first leading-tag/header byte. */
    std::size_t item_start_{};
    /** Current leading tag count. */
    std::size_t tags_{};
    /** A successful initial options check lasts for the entire input, including sequences. */
    bool prepared_{};
    /** First failure retained until reset. */
    std::optional<basic_diagnostic<Traits>> failure_{};
    /** Internal event value. */
    using event_type = basic_event_view<Traits>;
    /** Optional next event, with nullopt meaning more input is needed. */
    using next_result = basic_result<std::optional<event_type>, Traits>;

    /** Adds the currently active root-most structural path. */
    [[nodiscard]] basic_diagnostic<Traits> located(errc code, error_stage stage, std::size_t offset,
                                                   std::size_t item) const {
        auto error = detail::failure<Traits>(code, stage, offset, item);
        for (std::size_t i = 0; i < stack_.size(); ++i) {
            auto const& current = stack_[i];
            if (current.major == 4) {
                error.append({path_kind::array_element, current.observed});
            } else if (current.major == 5) {
                error.append({
                    current.value_pending ? path_kind::map_value : path_kind::map_key,
                    current.observed,
                });
            } else if (current.indefinite) {
                error.append({path_kind::string_chunk, current.chunk_index});
            }
        }
        return error;
    }

    /** Accounts for consumed bytes without overflowing physical offsets. */
    basic_result<void, Traits> consume(std::size_t count, std::size_t& consumed) {
        if (count > options_.max_input_bytes - offset_) {
            return located(errc::size_limit, error_stage::resource, options_.max_input_bytes,
                           item_start_);
        }
        offset_ += count;
        consumed += count;
        return {};
    }

    /** Records a complete value before its callback can suspend processing. */
    void complete_value() noexcept {
        tags_ = 0;
        if (stack_.empty()) {
            phase_ = phase::document_end;
            return;
        }
        auto& parent = stack_.back();
        if (parent.major == 5 && !parent.value_pending) {
            parent.value_pending = true;
        } else {
            parent.value_pending = false;
            ++parent.observed;
        }
        phase_ = phase::header;
    }

    /** Closes a container and commits its parent position before emitting the event. */
    event_type close_container() {
        const auto current = stack_.back();
        stack_.pop_back();
        complete_value();
        return event_type(current.major == 4 ? event_kind::end_array : event_kind::end_map,
                          {offset_, current.item_start}, current.observed);
    }

    /** Closes a string and commits its parent position before emitting the event. */
    event_type close_string() {
        const auto current = stack_.back();
        stack_.pop_back();
        complete_value();
        return event_type(current.major == 3 ? event_kind::end_text : event_kind::end_bytes,
                          {offset_, current.item_start}, current.observed);
    }

    /** Recognizes container completion without requiring input for definite end events. */
    [[nodiscard]] bool definite_container_done() const noexcept {
        if (stack_.empty()) {
            return false;
        }
        auto const& current = stack_.back();
        return current.major >= 4 && !current.indefinite && current.observed == current.declared &&
               !current.value_pending;
    }

    /** Checks whether this header belongs to an encoded indefinite string chunk. */
    [[nodiscard]] bool in_chunks() const noexcept {
        return !stack_.empty() && stack_.back().major < 4;
    }

    /** Retains only a partial header, never an arbitrary input fragment. */
    basic_result<bool, Traits> gather_header(bytes_view input, std::size_t& consumed) {
        if (header_used_ == 0) {
            if (consumed == input.size()) {
                return false;
            }
            header_start_ = offset_;
            if (tags_ == 0) {
                item_start_ = offset_;
            }
            if (work_.examined == options_.max_items) {
                return located(errc::size_limit, error_stage::resource, offset_, item_start_);
            }
            ++work_.examined;
            const auto additional = input[consumed] & 0x1fU;
            header_needed_ =
                1 +
                (additional >= 24 && additional <= 27 ? std::size_t{1} << (additional - 24U) : 0);
        }
        while (header_used_ != header_needed_ && consumed != input.size()) {
            const auto byte = input[consumed];
            const auto advanced = consume(1, consumed);
            if (!advanced) {
                return advanced.error();
            }
            header_bytes_[header_used_++] = byte;
        }
        return header_used_ == header_needed_;
    }

    /** Reuses the wire decoder and maps its local offsets into the original transport stream. */
    basic_result<detail::header, Traits> decode_header() {
        detail::traversal_state local{};
        auto value = detail::read_wire_header<Traits>(bytes_view(header_bytes_).first(header_used_),
                                                      0, {}, local);
        header_used_ = 0;
        if (!value) {
            return located(static_cast<errc>(value.error().code.value()), value.error().stage,
                           header_start_ + value.error().offset.value_or(0), item_start_);
        }
        value->start = item_start_;
        value->type_offset = header_start_;
        value->payload = offset_;
        value->tag_count = tags_;
        return *value;
    }

    /** Retain the argument-width decision before the next head reuses the buffer.
        Floats carry their exact bits and width. Indefinite heads have no argument.
    */
    [[nodiscard]] event_location header_location(detail::header const& value) const noexcept {
        return {
            .offset = value.type_offset,
            .item_offset = value.start,
            .non_preferred = value.major != 7 && !value.indefinite &&
                             !detail::preferred_argument(header_bytes_, 0),
        };
    }

    /** Publishes a scalar after committing the completed-item state. */
    next_result scalar(detail::header const& value) {
        const auto location = header_location(value);
        complete_value();
        switch (value.type) {
            case kind::unsigned_integer:
                return std::optional<event_type>(std::in_place, event_kind::unsigned_integer,
                                                 location, value.argument);
            case kind::negative_integer:
                return std::optional<event_type>(std::in_place, event_kind::negative_integer,
                                                 location, value.argument);
            case kind::floating_point:
                return std::optional<event_type>(std::in_place, event_kind::floating_point,
                                                 location, value.floating());
            case kind::boolean:
                return std::optional<event_type>(std::in_place, event_kind::boolean, location,
                                                 value.argument == 21);
            case kind::null:
                return std::optional<event_type>(std::in_place, event_kind::null, location);
            case kind::undefined:
                return std::optional<event_type>(std::in_place, event_kind::undefined, location);
            case kind::simple:
                return std::optional<event_type>(std::in_place, event_kind::simple, location,
                                                 static_cast<std::uint8_t>(value.argument));
            default:
                return located(errc::invalid_state, error_stage::syntax, value.type_offset,
                               value.start);
        }
    }

    /** Starts an array, map or string without allocating from its advertised count. */
    next_result open_value(detail::header const& value) {
        // Strings cannot contain other values. All parents of a new value are containers.
        if (value.major >= 4 && stack_.size() >= options_.max_depth.value_or(Traits::max_depth)) {
            return located(errc::depth_limit, error_stage::resource, value.type_offset,
                           value.start);
        }
        if (stack_.size() == stack_.capacity()) {
            return located(errc::depth_limit, error_stage::resource, value.type_offset,
                           value.start);
        }
        if (value.major < 4 && !value.indefinite &&
            (value.argument > options_.max_string_bytes ||
             // NOLINTNEXTLINE(readability-redundant-parentheses)
             value.argument > (std::numeric_limits<std::size_t>::max)())) {
            return located(errc::size_limit, error_stage::resource, value.type_offset, value.start);
        }
        frame current{};
        current.major = value.major;
        current.indefinite = value.indefinite;
        current.declared = value.argument;
        current.item_start = value.start;
        current.chunk_start = value.type_offset;
        current.chunk_declared = value.argument;
        current.chunk_remaining = value.argument;
        stack_.push_back(current);
        tags_ = 0;
        if (value.major >= 4) {
            phase_ = phase::header;
        } else {
            phase_ = value.indefinite ? phase::header : phase::chunk_begin;
        }
        constexpr std::array<event_kind, 4> opening{
            event_kind::begin_bytes,
            event_kind::begin_text,
            event_kind::begin_array,
            event_kind::begin_map,
        };
        const auto event = opening[value.major - 2];
        return std::optional<event_type>(std::in_place, event, header_location(value),
                                         value.declared_size());
    }

    /** Accepts only definite same-kind chunks and checks aggregate size before payload. */
    next_result open_chunk(detail::header const& value) {
        auto& current = stack_.back();
        if (value.major != current.major || value.indefinite) {
            return located(errc::invalid_string_chunk, error_stage::syntax, value.type_offset,
                           value.type_offset);
        }
        if (value.argument > options_.max_string_bytes - current.observed ||
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            value.argument > (std::numeric_limits<std::size_t>::max)()) {
            return located(errc::size_limit, error_stage::resource, value.type_offset,
                           value.type_offset);
        }
        current.chunk_start = value.type_offset;
        current.chunk_declared = value.argument;
        current.chunk_remaining = value.argument;
        current.utf8 = {};
        phase_ = phase::payload;
        return std::optional<event_type>(
            std::in_place,
            current.major == 3 ? event_kind::begin_text_chunk : event_kind::begin_bytes_chunk,
            header_location(value), value.argument);
    }

    /** Emits one tag after checking the fixed per-item tag capacity. */
    next_result tag_event(detail::header const& value) {
        if (tags_ >= options_.max_tags_per_item.value_or(Traits::max_tags_per_item)) {
            return located(errc::tag_limit, error_stage::resource, value.type_offset, value.start);
        }
        ++tags_;
        return std::optional<event_type>(std::in_place, event_kind::tag, header_location(value),
                                         value.argument);
    }

    /** Produces a header/boundary event or asks for more transport input. */
    next_result header_event(bytes_view input, std::size_t& consumed) {
        if (header_used_ == 0 && tags_ == 0) {
            if (definite_container_done()) {
                return std::optional<event_type>(close_container());
            }
            if (!stack_.empty() && stack_.back().indefinite && consumed != input.size() &&
                input[consumed] == 0xff) {
                auto const& current = stack_.back();
                if (current.major == 5 && current.value_pending) {
                    return located(errc::unexpected_break, error_stage::syntax, offset_, offset_);
                }
                const auto advanced = consume(1, consumed);
                if (!advanced) {
                    return advanced.error();
                }
                return std::optional<event_type>(current.major < 4 ? close_string()
                                                                   : close_container());
            }
        }
        const auto gathered = gather_header(input, consumed);
        if (!gathered) {
            return gathered.error();
        }
        if (!*gathered) {
            return std::optional<event_type>{};
        }
        const auto value = decode_header();
        if (!value) {
            return value.error();
        }
        if (in_chunks()) {
            return open_chunk(*value);
        }
        if (value->major == 6) {
            return tag_event(*value);
        }
        if (value->major >= 2 && value->major <= 5) {
            return open_value(*value);
        }
        return scalar(*value);
    }

    /** Validates and delivers a borrowed transport fragment without retaining it. */
    next_result payload_event(bytes_view input, std::size_t& consumed) {
        auto& current = stack_.back();
        if (consumed == input.size()) {
            return std::optional<event_type>{};
        }
        const auto length =
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            (std::min)({
                static_cast<std::size_t>(current.chunk_remaining),
                input.size() - consumed,
                options_.max_input_bytes - offset_,
            });
        if (length == 0) {
            return located(errc::size_limit, error_stage::resource, offset_,
                           current.payload_item_offset());
        }
        const auto payload = input.subspan(consumed, length);
        const auto start = offset_;
        if (current.major == 3) {
            const auto checked = current.utf8.push_span(payload);
            if (checked != length) {
                const auto advanced = consume(checked + 1, consumed);
                if (!advanced) {
                    return advanced.error();
                }
                return located(errc::invalid_utf8, error_stage::text, start + checked,
                               current.payload_item_offset());
            }
        }
        const auto advanced = consume(length, consumed);
        if (!advanced) {
            return advanced.error();
        }
        current.chunk_remaining -= length;
        current.observed += length;
        if (current.chunk_remaining == 0) {
            phase_ = phase::chunk_end;
        }
        const event_location location{start, current.chunk_start};
        if (current.major == 3) {
            return std::optional<event_type>(
                std::in_place, event_kind::text_part, location,
                std::string_view(reinterpret_cast<char const*>(payload.data()), payload.size()));
        }
        return std::optional<event_type>(std::in_place, event_kind::bytes_part, location, payload);
    }

public:
    /** Starts a new traversal with the supplied limits and validation policy. */
    explicit machine(read_options options) : options_(options) {}

    // Suppress destructive moves. The phase and its active frames form one snapshot.
    // Boost.Container checks overflow even for a copy between equal fixed capacities.
    // Neither that branch nor an element exception is possible here.
    static_assert(std::is_nothrow_copy_constructible_v<frame> &&
                  std::is_nothrow_copy_assignable_v<frame>);
    /** Copies the current phase together with its active frames and input position. */
    machine(machine const&) noexcept = default;  // NOLINT(bugprone-exception-escape)

    /** Replaces the entire traversal state while preserving the source snapshot. */
    machine& operator=(machine const&) noexcept = default;  // NOLINT(bugprone-exception-escape)

    /** Absolute physical position, including completed sequence roots. */
    [[nodiscard]] std::size_t offset() const noexcept { return offset_; }

    /** The final document boundary has already been delivered. */
    [[nodiscard]] bool complete() const noexcept { return phase_ == phase::complete; }

    /** Preserves the first native or handler-provided diagnostic. */
    basic_diagnostic<Traits> poison(basic_diagnostic<Traits> error) {
        if (!failure_) {
            failure_ = error;
        }
        return *failure_;
    }

    /** Check the full size for bounded input and charge transport bytes as they arrive. */
    [[nodiscard]] basic_result<void, Traits> prepare(std::size_t input_size) {
        if (failure_) {
            return *failure_;
        }
        if (prepared_) {
            return {};
        }
        const auto configuration = detail::check_read_options<Traits>(options_, input_size);
        if (!configuration) {
            return poison(configuration.error());
        }
        prepared_ = true;
        return {};
    }

    /** Preserve the path on an illegal parser transition. */
    [[nodiscard]] basic_diagnostic<Traits> invalid_state(bool suspended) {
        return poison(located(errc::invalid_state, error_stage::syntax, offset_,
                              suspended ? item_start_ : root_origin_));
    }

    /** Diagnose a final transport boundary that cuts an item short. */
    [[nodiscard]] basic_diagnostic<Traits> unexpected_end() {
        std::size_t item = header_used_ != 0 || tags_ != 0 ? item_start_ : offset_;
        if (!stack_.empty() && stack_.back().major < 4 && phase_ == phase::payload) {
            item = stack_.back().payload_item_offset();
        }
        return poison(located(errc::unexpected_eof, error_stage::syntax, offset_, item));
    }

    /** Advance after document_end without renewing the byte and item budgets. */
    void next_root() noexcept {
        root_origin_ = offset_;
        phase_ = phase::document_begin;
    }

    /** Start a new input with the current policy. */
    void reset() {
        phase_ = phase::document_begin;
        stack_.clear();
        offset_ = 0;
        work_ = {};
        header_used_ = 0;
        header_needed_ = 0;
        header_start_ = 0;
        item_start_ = 0;
        tags_ = 0;
        prepared_ = false;
        failure_.reset();
        root_origin_ = 0;
    }

    /** Install a new policy for an independent traversal. */
    void reset(read_options options) {
        options_ = options;
        reset();
    }

    // Only the complete-span adapter uses these two shortcuts. Inlining them
    // lets it consume the decoded header or payload without passing it back
    // through a second stack frame.
    /** Deliver a definite text payload from a prepared, stable span.
        A malformed byte suppresses delivery. An incomplete final scalar fails at
        chunk end, after the typed reader has had its chance to reject the payload.
        Both errors reach next_event without a second validation pass.
    */
    [[nodiscard]] BOOST_FORCEINLINE bool take_text(bytes_view input, std::size_t& position,
                                                   bytes_view& payload, event_location& location) {
        if (phase_ != phase::header || header_used_ != 0 || tags_ != 0 ||
            position == input.size() || (input[position] >> 5U) != 3 || definite_container_done() ||
            in_chunks() || work_.examined >= options_.max_items) {
            return false;
        }
        auto next = position + 1;
        std::size_t size = input[position] & 0x1fU;
        bool non_preferred = false;
        if (size >= 24) {
            auto head = initial_header(input[position], position);
            if (!read_definite_argument(input, head) ||
                head.argument > input.size() - head.payload) {
                return false;
            }
            next = head.payload;
            size = static_cast<std::size_t>(head.argument);
            non_preferred = !preferred_argument(input, position);
        }
        if (size > options_.max_string_bytes || size > input.size() - next) {
            return false;
        }
        auto const data = input.subspan(next, size);
        utf8_state utf8;
        auto const checked = utf8.push_span(data);
        payload = data.empty() ? bytes_view{} : data;
        location = {
            .offset = data.empty() ? position : next,
            .item_offset = position,
            .non_preferred = non_preferred,
        };
        item_start_ = position;
        header_start_ = position;
        ++work_.examined;
        if (checked != size || !utf8.complete()) {
            failure_ = located(errc::invalid_utf8, error_stage::text, next + checked, position);
            phase_ = phase::text_error;
            position = next + checked + (checked != size ? 1U : 0U);
            offset_ = position;
            return checked == size;
        }
        position = next + size;
        offset_ = position;
        complete_value();
        return true;
    }

    /** Consume a complete integer with the same header decoder as the parser. */
    [[nodiscard]] BOOST_FORCEINLINE bool take_integer(bytes_view input, std::size_t& position,
                                                      header& out) {
        if (phase_ != phase::header || header_used_ != 0 || tags_ != 0 ||
            position == input.size() || input[position] >= 0x40 || definite_container_done() ||
            in_chunks() || work_.examined >= options_.max_items) {
            return false;
        }
        auto head = initial_header(input[position], position);
        if (!read_definite_argument(input, head)) {
            return false;
        }
        head.type = header_kind(head);
        ++work_.examined;
        item_start_ = position;
        header_start_ = position;
        position = head.payload;
        offset_ = position;
        out = head;
        complete_value();
        return true;
    }

    /** Emit an ordinary boundary event for complete short container heads or ends. */
    next_result next_boundary(bytes_view input, std::size_t& position) {
        if (phase_ == phase::header && header_used_ == 0 && tags_ == 0 && !in_chunks()) {
            if (definite_container_done()) {
                return std::optional<event_type>(close_container());
            }
            if (position != input.size() && work_.examined < options_.max_items) {
                auto const first = input[position];
                if (first >= 0x80 && first < 0xc0 && (first & 0x1fU) < 24) {
                    item_start_ = position;
                    header_start_ = position;
                    header_bytes_[0] = first;
                    ++work_.examined;
                    ++position;
                    offset_ = position;
                    auto h = initial_header(first, item_start_);
                    h.argument = h.additional;
                    h.type = header_kind(h);
                    return open_value(h);
                }
            }
        }
        return next_event(input, position);
    }

    /** Drains zero-byte end events before reporting need_input. */
    next_result next_event(bytes_view input, std::size_t& consumed) {
        for (;;) {
            switch (phase_) {
                case phase::document_begin:
                    phase_ = phase::header;
                    return std::optional<event_type>(
                        std::in_place, event_kind::document_begin,
                        event_location{.offset = offset_, .item_offset = root_origin_});
                case phase::header: return header_event(input, consumed);
                case phase::chunk_begin: {
                    auto const& current = stack_.back();
                    phase_ = phase::payload;
                    return std::optional<event_type>(
                        std::in_place,
                        current.major == 3 ? event_kind::begin_text_chunk
                                           : event_kind::begin_bytes_chunk,
                        event_location{current.chunk_start, current.chunk_start},
                        current.chunk_declared);
                }
                case phase::payload:
                    if (stack_.back().chunk_remaining == 0) {
                        phase_ = phase::chunk_end;
                        continue;
                    }
                    return payload_event(input, consumed);
                case phase::chunk_end: {
                    auto& current = stack_.back();
                    if (current.major == 3 && !current.utf8.complete()) {
                        return located(errc::invalid_utf8, error_stage::text, offset_,
                                       current.payload_item_offset());
                    }
                    phase_ = current.indefinite ? phase::header : phase::string_end;
                    ++current.chunk_index;
                    return std::optional<event_type>(std::in_place,
                                                     current.major == 3
                                                         ? event_kind::end_text_chunk
                                                         : event_kind::end_bytes_chunk,
                                                     event_location{offset_, current.chunk_start});
                }
                case phase::string_end: return std::optional<event_type>(close_string());
                case phase::document_end:
                    phase_ = phase::complete;
                    return std::optional<event_type>(
                        std::in_place, event_kind::document_end,
                        event_location{.offset = offset_, .item_offset = root_origin_});
                case phase::complete: return std::optional<event_type>{};
                case phase::text_error: return failure_ ? *failure_ : invalid_state(false);
            }
        }
    }
};

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_MACHINE_HPP
