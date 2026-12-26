// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_HANDLER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_HANDLER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/events.hpp>
#include <webcpp/data_formats/cbor/detail/event_receiver.hpp>
#include <webcpp/data_formats/cbor/detail/header.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>

#include <webcpp/wire/project.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::cbor::adapters {

namespace detail {

/** Deliver translated events to a Wire visitor and map its flow to parser actions. */
template <class Visitor, class Traits>
class wire_consumer {
    Visitor visitor_;
    event_translator<Traits> translator_{};
    std::size_t skipping_{};

public:
    /** Own or reference the visitor. */
    explicit wire_consumer(Visitor visitor) : visitor_(std::forward<Visitor>(visitor)) {}

    /** The visitor. */
    Visitor& visitor() noexcept { return visitor_; }

    /** The visitor. */
    [[nodiscard]] Visitor const& visitor() const noexcept { return visitor_; }

    /** Deliver a complete definite text string directly to a typed reader. */
    basic_result<void, Traits> text(bytes_view bytes, event_location location) {
        if (skipping_ == 0) {
            auto const event = translator_.text(bytes, location);
            boost::system::error_code ec;
            visitor_(event, ec);
            if (ec) {
                return translator_.failure(ec, location);
            }
            translator_.complete();
        }
        return {};
    }

    /** Deliver one complete integer to the typed reader. */
    basic_result<void, Traits> integer(bytes_view bytes, cbor::detail::header const& head) {
        if (skipping_ == 0) {
            auto const event = translator_.integer(bytes, head);
            boost::system::error_code ec;
            visitor_(event, ec);
            if (ec) {
                return translator_.failure(
                    ec, event_location{.offset = head.start, .item_offset = head.start});
            }
            translator_.complete();
        }
        return {};
    }

    /** Accept one native event. */
    basic_result<event_action, Traits> operator()(basic_event_view<Traits> const& native) {
        using kind = event_kind;
        if (native.type() == kind::document_begin) {
            translator_.reset();
            skipping_ = 0;
            return event_action::proceed;
        }
        if (skipping_ != 0) {
            if (native.type() == kind::begin_array || native.type() == kind::begin_map) {
                ++skipping_;
            } else if (native.type() == kind::end_array || native.type() == kind::end_map) {
                if (--skipping_ == 0) {
                    translator_.complete();
                }
            }
            return event_action::proceed;
        }
        auto const event = translator_.translate(native);
        if (!event) {
            return event_action::proceed;
        }
        boost::system::error_code ec;
        auto const action = visitor_(*event, ec);
        if (ec) {
            // A final string event can point back to the head or break.
            // All translated offsets come from native byte positions.
            auto location = native.location();
            location.offset = static_cast<std::size_t>(event->offset);
            return translator_.failure(ec, location);
        }
        if (action == wire::flow::skip && (event->kind == wire::event_kind::begin_array ||
                                           event->kind == wire::event_kind::begin_map)) {
            skipping_ = 1;
            return event_action::proceed;
        }
        translator_.commit(*event);
        return action == wire::flow::stop ? event_action::stop : event_action::proceed;
    }
};

}  // namespace detail

/** A basic_parser handler that drives a Wire visitor with generic events.

    Every native callback is translated as described for the generic event
    mapping; each yields at most one generic event. A visitor that returns
    wire::flow::stop after an event stops the parser after exactly that
    event: write_some reports parse_status::stopped and resuming with the
    unconsumed input continues with the next event, never repeating one.
    wire::flow::skip on a begin event consumes the container without
    delivering it, across any number of writes. A visitor error becomes the
    parser's sticky diagnostic, with stage conversion, the physical offset of
    the rejected event and the structural path of its position. Text and
    byte fragments borrow the current write's input and expire when the
    callback returns.
    @tparam Visitor A wire::visitor, owned by value, or an lvalue reference type.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Visitor, class Traits = default_traits>
    requires wire::visitor<std::remove_reference_t<Visitor>>
class wire_handler
    : public cbor::detail::event_receiver<detail::wire_consumer<Visitor, Traits>, Traits> {
    using base = cbor::detail::event_receiver<detail::wire_consumer<Visitor, Traits>, Traits>;

public:
    /** Take the visitor.
        @param visitor The consumer of generic events.
    */
    explicit wire_handler(Visitor visitor)
        : base(detail::wire_consumer<Visitor, Traits>(std::forward<Visitor>(visitor))) {}

    /** The visitor.
        @return The owned or referenced visitor.
    */
    std::remove_reference_t<Visitor>& visitor() noexcept { return this->consumer().visitor(); }

    /** The visitor.
        @return The owned or referenced visitor.
    */
    [[nodiscard]] std::remove_reference_t<Visitor> const& visitor() const noexcept {
        return this->consumer().visitor();
    }
};

/** An incremental CBOR parser that drives a Wire visitor.
    @tparam Visitor A wire::visitor, or an lvalue reference to one.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Visitor, class Traits = default_traits>
using wire_parser = basic_parser<wire_handler<Visitor, Traits>, Traits>;

namespace detail {

/** Parse one complete root of a stable input directly into a destination.

    The recognizer drives a typed_reader without an index. The input must hold
    exactly one root; trailing bytes are trailing_data at their offset.
    @tparam Traits Fixed storage and diagnostic capacities.
    @tparam T Destination type.
    @param out Destination that can be partially updated on failure.
    @param input Complete encoded root.
    @param options Read limits.
    @param projection Policy for unknown record keys.
    @return Success, or the first located diagnostic.
*/
template <class Traits, wire_destination T>
basic_result<void, Traits> parse_typed(T& out, bytes_view input, read_options options,
                                       wire::project_options projection) {
    using reader_type = wire::typed_reader<T, wire_binding, true>;
    cbor::detail::machine<Traits> machine(options);
    if (auto const ready = machine.prepare(input.size()); !ready) {
        return ready.error();
    }
    // Only typed reads of a stable, prepared span can use these shortcuts.
    // Incremental visitors retain their original stop and resume semantics.
    reader_type reader(out, projection);
    wire_consumer<reader_type&, Traits> consumer(reader);
    std::size_t position = 0;
    while (!machine.complete()) {
        // The initial byte only selects a candidate. The recognizer still owns
        // boundaries, tags, limits and the complete header grammar.
        auto const major = position == input.size() ? 7U : input[position] >> 5U;
        bytes_view text{};
        event_location location{};
        if (major == 3 && machine.take_text(input, position, text, location)) {
            if (auto const status = consumer.text(text, location); !status) {
                return status.error();
            }
            continue;
        }
        cbor::detail::header head{};
        if (major < 2 && machine.take_integer(input, position, head)) {
            if (auto const status = consumer.integer(input, head); !status) {
                return status.error();
            }
            continue;
        }
        auto const event = machine.next_boundary(input, position);
        if (!event) {
            return event.error();
        }
        if (!*event) {
            return machine.unexpected_end();
        }
        if (auto const action = consumer(**event); !action) {
            return action.error();
        }
    }
    if (position != input.size()) {
        return cbor::detail::failure<Traits>(errc::trailing_data, error_stage::syntax, position,
                                             position);
    }
    if (!reader.done()) {
        return cbor::detail::failure<Traits>(errc::invalid_state, error_stage::conversion, position,
                                             0);
    }
    return {};
}

}  // namespace detail

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_HANDLER_HPP
