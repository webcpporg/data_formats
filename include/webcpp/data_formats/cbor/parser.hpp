// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_PARSER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_PARSER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/machine.hpp>
#include <webcpp/data_formats/cbor/events.hpp>

#include <utility>

namespace webcpp::data_formats::cbor {

/** The complete concrete handler contract for one diagnostic-capacity policy.
 @tparam Handler The value-owned callback receiver.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Handler, class Traits>
concept event_handler_for = requires(Handler& handler, event_location location) {
    { handler.on_document_begin(location) } -> std::same_as<basic_result<event_action, Traits>>;
    { handler.on_document_end(location) } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_tag(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_unsigned_integer(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_negative_integer(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_floating_point(float_bits(), location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    { handler.on_boolean(bool{}, location) } -> std::same_as<basic_result<event_action, Traits>>;
    { handler.on_null(location) } -> std::same_as<basic_result<event_action, Traits>>;
    { handler.on_undefined(location) } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_simple(std::uint8_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_begin_array(std::optional<std::uint64_t>{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_end_array(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_begin_map(std::optional<std::uint64_t>{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_end_map(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_begin_text(std::optional<std::uint64_t>{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_begin_text_chunk(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_text_part(std::string_view{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    { handler.on_end_text_chunk(location) } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_end_text(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_begin_bytes(std::optional<std::uint64_t>{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_begin_bytes_chunk(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_bytes_part(bytes_view{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
    { handler.on_end_bytes_chunk(location) } -> std::same_as<basic_result<event_action, Traits>>;
    {
        handler.on_end_bytes(std::uint64_t{}, location)
    } -> std::same_as<basic_result<event_action, Traits>>;
};

/** A bounded incremental event parser owning its concrete handler by value.
 @tparam Handler The receiver implementing every required callback.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Handler, class Traits = default_traits>
    requires event_handler_for<Handler, Traits>
class basic_parser {
    /** Value-owned handler, which may explicitly borrow application storage. */
    Handler handler_;
    /** Grammar state independent of callback delivery. */
    detail::machine<Traits> machine_;
    /** Whether the last returned progress suspended after an accepted event. */
    bool stopped_{};
    /** Whether item_complete was already returned. */
    bool reported_complete_{};

    /** Internal event value. */
    using event_type = basic_event_view<Traits>;

    /** Calls the concrete handler for an internally well-typed event. */
    basic_result<event_action, Traits> dispatch(event_type const& event) {
        switch (event.type()) {
            case event_kind::document_begin: return handler_.on_document_begin(event.location());
            case event_kind::document_end: return handler_.on_document_end(event.location());
            case event_kind::tag: return handler_.on_tag(*event.as_uint64(), event.location());
            case event_kind::unsigned_integer:
                return handler_.on_unsigned_integer(*event.as_uint64(), event.location());
            case event_kind::negative_integer:
                return handler_.on_negative_integer(*event.as_uint64(), event.location());
            case event_kind::floating_point:
                return handler_.on_floating_point(*event.as_float_bits(), event.location());
            case event_kind::boolean:
                return handler_.on_boolean(*event.as_bool(), event.location());
            case event_kind::null: return handler_.on_null(event.location());
            case event_kind::undefined: return handler_.on_undefined(event.location());
            case event_kind::simple:
                return handler_.on_simple(*event.as_simple(), event.location());
            case event_kind::begin_array:
                return handler_.on_begin_array(*event.as_count(), event.location());
            case event_kind::end_array:
                return handler_.on_end_array(*event.as_uint64(), event.location());
            case event_kind::begin_map:
                return handler_.on_begin_map(*event.as_count(), event.location());
            case event_kind::end_map:
                return handler_.on_end_map(*event.as_uint64(), event.location());
            case event_kind::begin_text:
                return handler_.on_begin_text(*event.as_count(), event.location());
            case event_kind::begin_text_chunk:
                return handler_.on_begin_text_chunk(*event.as_uint64(), event.location());
            case event_kind::text_part:
                return handler_.on_text_part(*event.as_text_part(), event.location());
            case event_kind::end_text_chunk: return handler_.on_end_text_chunk(event.location());
            case event_kind::end_text:
                return handler_.on_end_text(*event.as_uint64(), event.location());
            case event_kind::begin_bytes:
                return handler_.on_begin_bytes(*event.as_count(), event.location());
            case event_kind::begin_bytes_chunk:
                return handler_.on_begin_bytes_chunk(*event.as_uint64(), event.location());
            case event_kind::bytes_part:
                return handler_.on_bytes_part(*event.as_bytes_part(), event.location());
            case event_kind::end_bytes_chunk: return handler_.on_end_bytes_chunk(event.location());
            case event_kind::end_bytes:
                return handler_.on_end_bytes(*event.as_uint64(), event.location());
        }
        return detail::failure<Traits>(errc::invalid_state, error_stage::syntax);
    }

public:
    /** Takes ownership of a concrete handler and bounded read policy.
     @param handler The callback receiver, which may be move-only.
     @param options Runtime limits checked on the first consuming operation.
    */
    explicit basic_parser(Handler handler, read_options options = {})
        : handler_(std::move(handler)), machine_(options) {}

    /** Accesses mutable handler-owned output state.
     @return The handler owned by this parser.
    */
    Handler& handler() noexcept { return handler_; }

    /** Accesses immutable handler-owned output state.
     @return The handler owned by this parser.
    */
    [[nodiscard]] Handler const& handler() const noexcept { return handler_; }

    /** Consumes one root while preserving partial headers and UTF-8 across writes.
     @param input Borrowed transport input valid during this call and its callbacks.
     @return Consumed bytes and progress, or the first sticky diagnostic.
    */
    [[nodiscard]] basic_result<parse_progress, Traits> write_some(bytes_view input) {
        const auto ready = machine_.prepare(0);
        if (!ready) {
            return ready.error();
        }
        if (reported_complete_) {
            return machine_.invalid_state(false);
        }
        stopped_ = false;
        std::size_t consumed = 0;
        for (;;) {
            if (machine_.complete()) {
                reported_complete_ = true;
                return parse_progress{.consumed = consumed, .status = parse_status::item_complete};
            }
            const auto event = machine_.next_event(input, consumed);
            if (!event) {
                return machine_.poison(event.error());
            }
            if (!*event) {
                return parse_progress{.consumed = consumed, .status = parse_status::need_input};
            }
            const auto action = dispatch(**event);
            if (!action) {
                return machine_.poison(action.error());
            }
            if (*action == event_action::stop) {
                stopped_ = true;
                return parse_progress{.consumed = consumed, .status = parse_status::stopped};
            }
        }
    }

    /** Asserts final input without invoking any handler callback.
     @return Success only after item_complete, otherwise a sticky state/EOF diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> finish() {
        const auto ready = machine_.prepare(0);
        if (!ready) {
            return ready.error();
        }
        if (stopped_) {
            return machine_.invalid_state(true);
        }
        if (reported_complete_) {
            return {};
        }
        return machine_.unexpected_end();
    }

    /** Clears parser state and offsets without resetting or calling the handler. */
    void reset() {
        machine_.reset();
        stopped_ = false;
        reported_complete_ = false;
    }
};

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_PARSER_HPP
