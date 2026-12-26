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
#include <webcpp/data_formats/cbor/detail/machine.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>

#include <webcpp/wire/input.hpp>
#include <webcpp/wire/project.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <optional>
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

/** Supply generic events from a prepared span until one typed root is complete. */
template <class Traits>
class typed_source {
    cbor::detail::machine<Traits> machine_;
    bytes_view input_;
    std::size_t position_{};
    event_translator<Traits> translator_{};
    event_location location_{};
    std::optional<basic_diagnostic<Traits>> failure_{};
    std::optional<wire::event_kind> pending_{};
    bool partial_{};

    wire::event fail(basic_diagnostic<Traits> const& error, boost::system::error_code& ec) {
        failure_ = error;
        ec = error.code;
        return {};
    }

    wire::event offer(wire::event event) {
        pending_ = event.kind;
        partial_ = event.partial;
        return event;
    }

    wire::event end(boost::system::error_code& ec, bool required) {
        if (position_ != input_.size()) {
            return fail(cbor::detail::failure<Traits>(errc::trailing_data, error_stage::syntax,
                                                      position_, position_),
                        ec);
        }
        if (required) {
            return fail(cbor::detail::failure<Traits>(errc::invalid_state, error_stage::conversion,
                                                      position_, 0),
                        ec);
        }
        return {};
    }

    wire::event advance(boost::system::error_code& ec, bool required) {
        // The next request acknowledges the previous event. Until then a
        // conversion failure needs the path of that event, including map side.
        if (pending_) {
            translator_.commit({.kind = *pending_, .partial = partial_});
        }
        for (;;) {
            // The initial byte only selects a candidate. The recognizer still
            // owns boundaries, tags, limits and the complete header grammar.
            auto const major = position_ == input_.size() ? 7U : input_[position_] >> 5U;
            bytes_view text{};
            if (major == 3 && machine_.take_text(input_, position_, text, location_)) {
                return offer(translator_.text(text, location_));
            }
            cbor::detail::header head{};
            if (major < 2 && machine_.take_integer(input_, position_, head)) {
                location_ = {.offset = head.start, .item_offset = head.start};
                return offer(translator_.integer(input_, head));
            }
            auto const native = machine_.next_boundary(input_, position_);
            if (!native) {
                return fail(native.error(), ec);
            }
            if (!*native) {
                return fail(machine_.unexpected_end(), ec);
            }
            if (auto const event = translator_.translate(**native)) {
                location_ = (**native).location();
                // A final string event can point back to the head or break.
                location_.offset = static_cast<std::size_t>(event->offset);
                return offer(*event);
            }
            if (machine_.complete()) {
                return end(ec, required);
            }
        }
    }

public:
    /** Bind a reader to a complete input. */
    typed_source(bytes_view input, read_options options) : machine_(options), input_(input) {}

    /** Check the options and input size before touching a destination. */
    basic_result<void, Traits> prepare() { return machine_.prepare(input_.size()); }

    /** Pull one event. CBOR distinguishes byte strings from arrays on the wire. */
    wire::event operator()(bool /*accepts_bytes*/, boost::system::error_code& ec) {
        return advance(ec, true);
    }

    /** Resolve the first failure or validate the final native boundaries. */
    basic_result<void, Traits> finish(boost::system::error_code ec) {
        if (ec) {
            return failure_ ? *failure_ : translator_.failure(ec, location_);
        }
        // A final payload can complete the destination before the recognizer
        // checks its UTF-8 boundary and delivers the end of the document.
        advance(ec, false);
        if (failure_) {
            return *failure_;
        }
        if (!machine_.complete()) {
            return translator_.failure(errc::invalid_state, location_);
        }
        return {};
    }
};

/** Parse one complete root of a stable input directly into a destination.

    Wire pulls events from the recognizer without an index. The input must
    hold exactly one root. Any trailing bytes are rejected at their offset.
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
    typed_source<Traits> source(input, options);
    if (auto const ready = source.prepare(); !ready) {
        return ready.error();
    }
    boost::system::error_code ec;
    wire::read_value<wire_binding>(out, source, ec, projection);
    return source.finish(ec);
}

}  // namespace detail

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_HANDLER_HPP
