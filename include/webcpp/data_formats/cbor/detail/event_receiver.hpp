// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_EVENT_RECEIVER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_EVENT_RECEIVER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/events.hpp>

namespace webcpp::data_formats::cbor::detail {

/** Owns a concrete consumer and forwards the complete parser callback vocabulary. */
template <class Consumer, class Traits>
class event_receiver {
    /** Consumer ownership, without type erasure or virtual dispatch. */
    Consumer consumer_;

public:
    /** Takes ownership of the concrete callback consumer. */
    explicit event_receiver(Consumer consumer) : consumer_(std::move(consumer)) {}

    /** Returns mutable consumer state. */
    Consumer& consumer() noexcept { return consumer_; }

    /** Returns immutable consumer state. */
    [[nodiscard]] Consumer const& consumer() const noexcept { return consumer_; }

    /** Start of one root before leading tags. */
    basic_result<event_action, Traits> on_document_begin(event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::document_begin, location));
    }

    /** Completion of one root before external framing checks. */
    basic_result<event_action, Traits> on_document_end(event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::document_end, location));
    }

    /** A leading tag in encoded order. */
    basic_result<event_action, Traits> on_tag(std::uint64_t value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::tag, location, value));
    }

    /** An exact unsigned integer argument. */
    basic_result<event_action, Traits> on_unsigned_integer(std::uint64_t value,
                                                           event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::unsigned_integer, location, value));
    }

    /** An exact negative integer argument. */
    basic_result<event_action, Traits> on_negative_integer(std::uint64_t value,
                                                           event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::negative_integer, location, value));
    }

    /** An exact IEEE width and payload. */
    basic_result<event_action, Traits> on_floating_point(float_bits value,
                                                         event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::floating_point, location, value));
    }

    /** A boolean value. */
    basic_result<event_action, Traits> on_boolean(bool value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::boolean, location, value));
    }

    /** The null value. */
    basic_result<event_action, Traits> on_null(event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::null, location));
    }

    /** The undefined value. */
    basic_result<event_action, Traits> on_undefined(event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::undefined, location));
    }

    /** An unassigned legal simple value. */
    basic_result<event_action, Traits> on_simple(std::uint8_t value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::simple, location, value));
    }

    /** An array opening and its optional declared count. */
    basic_result<event_action, Traits> on_begin_array(std::optional<std::uint64_t> value,
                                                      event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::begin_array, location, value));
    }

    /** An array closing and observed item count. */
    basic_result<event_action, Traits> on_end_array(std::uint64_t value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::end_array, location, value));
    }

    /** A map opening and optional declared pair count. */
    basic_result<event_action, Traits> on_begin_map(std::optional<std::uint64_t> value,
                                                    event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::begin_map, location, value));
    }

    /** A map closing and observed pair count. */
    basic_result<event_action, Traits> on_end_map(std::uint64_t value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::end_map, location, value));
    }

    /** A text string opening and optional declared bytes. */
    basic_result<event_action, Traits> on_begin_text(std::optional<std::uint64_t> value,
                                                     event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::begin_text, location, value));
    }

    /** A definite logical or encoded text chunk opening. */
    basic_result<event_action, Traits> on_begin_text_chunk(std::uint64_t value,
                                                           event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::begin_text_chunk, location, value));
    }

    /** A provisional transport fragment of text payload. */
    basic_result<event_action, Traits> on_text_part(std::string_view value,
                                                    event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::text_part, location, value));
    }

    /** Completion of a valid UTF-8 chunk. */
    basic_result<event_action, Traits> on_end_text_chunk(event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::end_text_chunk, location));
    }

    /** Completion of text and observed payload bytes. */
    basic_result<event_action, Traits> on_end_text(std::uint64_t value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::end_text, location, value));
    }

    /** A byte string opening and optional declared bytes. */
    basic_result<event_action, Traits> on_begin_bytes(std::optional<std::uint64_t> value,
                                                      event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::begin_bytes, location, value));
    }

    /** A definite logical or encoded byte chunk opening. */
    basic_result<event_action, Traits> on_begin_bytes_chunk(std::uint64_t value,
                                                            event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::begin_bytes_chunk, location, value));
    }

    /** A borrowed transport fragment of binary payload. */
    basic_result<event_action, Traits> on_bytes_part(bytes_view value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::bytes_part, location, value));
    }

    /** Completion of one binary chunk. */
    basic_result<event_action, Traits> on_end_bytes_chunk(event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::end_bytes_chunk, location));
    }

    /** Completion of binary payload and observed byte count. */
    basic_result<event_action, Traits> on_end_bytes(std::uint64_t value, event_location location) {
        return consumer_(basic_event_view<Traits>(event_kind::end_bytes, location, value));
    }
};

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_EVENT_RECEIVER_HPP
