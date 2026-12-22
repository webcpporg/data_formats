// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_EVENTS_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/diagnostic.hpp>

#include <boost/variant2/variant.hpp>

#include <concepts>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::cbor {

/** A parser callback's successful control decision. */
enum class event_action {
    /** Continue consuming input and pending events. */ proceed,
    /** Suspend after accepting this event exactly once. */ stop,
};

/** A parser's successful incremental progress state. */
enum class parse_status {
    /** All pending zero-byte events were emitted and more input is needed. */ need_input,
    /** The single root and its document-end event completed. */ item_complete,
    /** A callback accepted its event and requested suspension. */ stopped,
};

/** Successful progress over one supplied input span. */
struct parse_progress {
    /** Bytes consumed from this call's span. */
    std::size_t consumed{};
    /** Completion, suspension or need for more input. */
    parse_status status{};
};

/** Physical source location for an event. */
struct event_location {
    /** Zero-based physical offset of the event or first fragment byte. */
    std::size_t offset{};
    /** Physical initial byte of the affected item or encoded chunk. */
    std::size_t item_offset{};
    /** True for an integer, tag or definite length head with an overlong argument.

        Other events, including payload fragments and synthetic boundaries, leave this false.
    */
    bool non_preferred{};
};

/** The exact parser callback vocabulary without the on_ prefix. */
enum class event_kind {
    /** Start of one root before leading tags. */ document_begin,
    /** Completion of one root before external framing checks. */ document_end,
    /** A leading tag in encoded order. */ tag,
    /** An exact unsigned integer argument. */ unsigned_integer,
    /** An exact negative integer argument. */ negative_integer,
    /** An exact IEEE width and payload. */ floating_point,
    /** A boolean value. */ boolean,
    /** The null value. */ null,
    /** The undefined value. */ undefined,
    /** An unassigned legal simple value. */ simple,
    /** An array opening and its optional declared count. */ begin_array,
    /** An array closing and observed item count. */ end_array,
    /** A map opening and optional declared pair count. */ begin_map,
    /** A map closing and observed pair count. */ end_map,
    /** A text string opening and optional declared bytes. */ begin_text,
    /** A definite logical or encoded text chunk opening. */ begin_text_chunk,
    /** A provisional transport fragment of text payload. */ text_part,
    /** Completion of a valid UTF-8 chunk. */ end_text_chunk,
    /** Completion of text and observed payload bytes. */ end_text,
    /** A byte string opening and optional declared bytes. */ begin_bytes,
    /** A definite logical or encoded byte chunk opening. */ begin_bytes_chunk,
    /** A borrowed transport fragment of binary payload. */ bytes_part,
    /** Completion of one binary chunk. */ end_bytes_chunk,
    /** Completion of binary payload and observed byte count. */ end_bytes,
};

/** A complete-buffer pull cursor preserving its traits.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_cursor;

/** A bounded copyable event descriptor with exact kind-checked payload access.
 @tparam Traits The diagnostic capacity policy for accessor failures.
*/
template <class Traits>
class basic_event_view {
    /** Exact callback payload alternatives. */
    using payload_type = boost::variant2::variant<boost::variant2::monostate, std::uint64_t,
                                                  std::optional<std::uint64_t>, std::uint8_t, bool,
                                                  float_bits, std::string_view, bytes_view>;
    /** The event discriminator. */
    event_kind kind_{};
    /** Physical source location. */
    event_location location_{};
    /** Borrowed or scalar callback payload. */
    payload_type payload_{};

    /** Returns a typed payload only after the public accessor checked its kind. */
    template <class T>
    [[nodiscard]] basic_result<T, Traits> payload() const {
        const auto* value = boost::variant2::get_if<T>(&payload_);
        if (value == nullptr) {
            return mismatch();
        }
        return *value;
    }

    /** Creates a nonallocating location-preserving type error. */
    [[nodiscard]] basic_diagnostic<Traits> mismatch() const {
        return detail::failure<Traits>(errc::type_mismatch, error_stage::conversion,
                                       location_.offset, location_.item_offset);
    }

public:
    /** Constructs an event without payload.
     @param kind Exact callback discriminator.
     @param location Physical source location.
    */
    basic_event_view(event_kind kind, event_location location) : kind_(kind), location_(location) {}

    /** Constructs an event with the callback's exact payload type.
     @tparam Payload A supported callback payload alternative.
     @param kind Exact callback discriminator.
     @param location Physical source location.
     @param value Scalar value or borrowed payload.
    */
    template <class Payload>
        requires std::constructible_from<payload_type, Payload>
    basic_event_view(event_kind kind, event_location location, Payload value)
        : kind_(kind), location_(location), payload_(std::move(value)) {}

    /** Returns the callback discriminator.
     @return The event kind.
    */
    [[nodiscard]] event_kind type() const noexcept { return kind_; }

    /** Returns the physical source location.
     @return The event and item offsets.
    */
    [[nodiscard]] event_location location() const noexcept { return location_; }

    /** Accesses this event's exact std::uint64_t callback payload.
     @return The payload or a located type_mismatch diagnostic.
    */
    [[nodiscard]] basic_result<std::uint64_t, Traits> as_uint64() const {
        switch (kind_) {
            case event_kind::tag:
            case event_kind::unsigned_integer:
            case event_kind::negative_integer:
            case event_kind::end_array:
            case event_kind::end_map:
            case event_kind::begin_text_chunk:
            case event_kind::end_text:
            case event_kind::begin_bytes_chunk:
            case event_kind::end_bytes: return payload<std::uint64_t>();
            default: return mismatch();
        }
    }

    /** Accesses this event's exact std::optional<std::uint64_t> callback payload.
     @return The payload or a located type_mismatch diagnostic.
    */
    [[nodiscard]] basic_result<std::optional<std::uint64_t>, Traits> as_count() const {
        switch (kind_) {
            case event_kind::begin_array:
            case event_kind::begin_map:
            case event_kind::begin_text:
            case event_kind::begin_bytes: return payload<std::optional<std::uint64_t>>();
            default: return mismatch();
        }
    }

    /** Accesses this event's exact std::uint8_t callback payload.
     @return The payload or a located type_mismatch diagnostic.
    */
    [[nodiscard]] basic_result<std::uint8_t, Traits> as_simple() const {
        if (kind_ == event_kind::simple) {
            return payload<std::uint8_t>();
        }
        return mismatch();
    }

    /** Accesses this event's exact bool callback payload.
     @return The payload or a located type_mismatch diagnostic.
    */
    [[nodiscard]] basic_result<bool, Traits> as_bool() const {
        if (kind_ == event_kind::boolean) {
            return payload<bool>();
        }
        return mismatch();
    }

    /** Accesses this event's exact float_bits callback payload.
     @return The payload or a located type_mismatch diagnostic.
    */
    [[nodiscard]] basic_result<float_bits, Traits> as_float_bits() const {
        if (kind_ == event_kind::floating_point) {
            return payload<float_bits>();
        }
        return mismatch();
    }

    /** Accesses this event's exact std::string_view callback payload.
     @return The payload or a located type_mismatch diagnostic.
    */
    [[nodiscard]] basic_result<std::string_view, Traits> as_text_part() const {
        if (kind_ == event_kind::text_part) {
            return payload<std::string_view>();
        }
        return mismatch();
    }

    /** Accesses this event's exact bytes_view callback payload.
     @return The payload or a located type_mismatch diagnostic.
    */
    [[nodiscard]] basic_result<bytes_view, Traits> as_bytes_part() const {
        if (kind_ == event_kind::bytes_part) {
            return payload<bytes_view>();
        }
        return mismatch();
    }
};

/** Default-capacity event descriptor. */
using event_view = basic_event_view<default_traits>;

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_EVENTS_HPP
