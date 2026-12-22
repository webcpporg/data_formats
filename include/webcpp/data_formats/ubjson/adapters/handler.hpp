// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_HANDLER_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_HANDLER_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/adapters/binding.hpp>
#include <webcpp/data_formats/ubjson/basic_parser.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <webcpp/wire/event.hpp>
#include <webcpp/wire/project.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::ubjson::adapters {

/** A basic_parser handler that drives a Wire visitor with generic events.

    Each native event of the token machine becomes event::to_wire(), with
    its offset, position and depth; no-op bytes deliver nothing. A
    high-precision number split across writes is joined first, in storage
    bounded by limits::max_number_size, and delivered whole, so its kind
    (integer or decimal for an integral spelling, otherwise native `H`) and
    every conversion never depend on fragmentation. Strings and keys keep
    their fragments, as partial text events.

    The visitor's flow is honored: flow::skip on a begin event consumes the
    container and its end without delivering them, across any number of
    writes; flow::stop suspends the write after that event (write_some
    returns the bytes consumed so far, and the next call resumes). A
    visitor error stops the parser with that error, sticky, at the offset
    of the rejected event. An error on a fragment is held until the last
    fragment of that string or key: the rest is checked by the grammar but
    not delivered, so a payload that turns out malformed or truncated
    reports its grammar error, and the outcome is the same for every split
    of the input and for a cursor, which delivers whole values. Payload
    slices borrow the current write's input and expire when the visitor
    returns.

    A visitor with `restart()` is re-armed at the start of every root, so a
    reset parser can read a new root into the same visitor.
    @tparam Visitor A wire::visitor, owned by value, or an lvalue reference type.
*/
template <class Visitor>
    requires wire::visitor<std::remove_reference_t<Visitor>>
class wire_handler {
    using code = boost::system::error_code;

    Visitor visitor_;
    std::string number_;
    code held_;
    std::size_t skipping_{};
    bool paused_{};

    static bool opens(event const& e) noexcept {
        return e.kind == event_kind::array_begin || e.kind == event_kind::object_begin;
    }

    static bool closes(event const& e) noexcept {
        return e.kind == event_kind::array_end || e.kind == event_kind::object_end;
    }

public:
    /** Construct the visitor in place.
        @tparam Args Constructor argument types.
        @param args Arguments forwarded to the visitor's constructor.
    */
    template <class... Args>
        requires std::constructible_from<Visitor, Args...>
    explicit wire_handler(Args&&... args) : visitor_(std::forward<Args>(args)...) {}

    /** The visitor.
        @return The owned or referenced visitor.
    */
    [[nodiscard]] std::remove_reference_t<Visitor>& visitor() noexcept { return visitor_; }

    /** The visitor.
        @return The owned or referenced visitor.
    */
    [[nodiscard]] std::remove_reference_t<Visitor> const& visitor() const noexcept {
        return visitor_;
    }

    /** Whether the visitor asked to suspend after the last event.
        @return True after flow::stop, until the next event.
    */
    [[nodiscard]] bool paused() const noexcept { return paused_; }

    /** Whether the active visitor accepts a run of optimized array elements.
        @return True when a run may replace individual uint8 events.
    */
    [[nodiscard]] bool accepts_bytes() const
        requires requires {
            { visitor_.accepts_bytes() } -> std::convertible_to<bool>;
        }
    {
        return skipping_ == 0 && !held_ && visitor_.accepts_bytes();
    }

    /** Deliver one borrowed run of optimized uint8 array elements.
        @param data Complete octets in the current input.
        @param offset Offset of the first octet.
        @param depth Depth of the elements.
        @param ec Set by the visitor on failure.
        @return True on success.
    */
    bool on_bytes(byte_view data, std::size_t offset, std::size_t depth, code& ec) {
        auto e = wire::make_bytes(data);
        e.where = wire::position::element;
        e.offset = offset;
        e.depth = static_cast<std::uint32_t>(depth);
        paused_ = visitor_(e, ec) == wire::flow::stop;
        return !ec;
    }

    /** Forget a previous root and re-arm a restartable visitor.
        @return true.
    */
    bool on_document_begin(code& /*ec*/) {
        number_.clear();
        held_.clear();
        skipping_ = 0;
        paused_ = false;
        if constexpr (requires { visitor_.restart(); }) {
            visitor_.restart();
        }
        return true;
    }

    /** Nothing to check: the machine completed the root.
        @return true.
    */
    bool on_document_end(code& /*ec*/) { return true; }

    /** Translate one native event and offer it to the visitor.
        @param e Native event of the token machine.
        @param ec Set by the visitor on failure.
        @return False when the visitor failed.
    */
    bool on_event(event const& e, code& ec) {
        paused_ = false;
        if (e.kind == event_kind::noop) {
            return true;
        }
        if (held_) {
            // Only the rest of the refused string or key can follow its fragment.
            if (e.partial) {
                return true;
            }
            ec = held_;
            held_.clear();
            return false;
        }
        if (skipping_ != 0) {
            if (opens(e)) {
                ++skipping_;
            } else if (closes(e)) {
                --skipping_;
            }
            return true;
        }
        wire::event generic;
        if (e.kind == event_kind::high_precision && (e.partial || !e.first())) {
            if (e.first()) {
                number_.clear();
            }
            number_.append(as_text(e.data));
            if (e.partial) {
                return true;
            }
            generic = e.to_wire();
            generic.partial = false;
            generic.data = as_bytes(number_);
            generic.offset = e.begin;
            ubjson::detail::project_number(generic, true, e.integral);
        } else {
            generic = e.to_wire();
        }
        auto const action = visitor_(generic, ec);
        if (ec) {
            if (!e.partial) {
                return false;
            }
            held_ = ec;
            ec.clear();
            return true;
        }
        if (action == wire::flow::skip && opens(e)) {
            skipping_ = 1;
        } else if (action == wire::flow::stop) {
            paused_ = true;
        }
        return true;
    }
};

namespace detail {

/** A typed reader re-armed for every root of a parser.
    @tparam T Destination type.
*/
template <destination T, bool Reuse = false>
class typed_visitor {
    T* out_;
    wire::project_options options_;
    std::optional<wire::typed_reader<T, input_binding, Reuse>> reader_;

public:
    /** Bind a destination.
        @param out Destination kept alive while the parser is used.
        @param options Policy for unknown record keys.
    */
    explicit typed_visitor(T* out, wire::project_options options = {}) noexcept
        : out_(out), options_(options) {}

    /** Start a new root: the destination is prepared at its first event.
        Without a destination every event reports invalid_argument. */
    void restart() {
        reader_.reset();
        if (out_) {
            reader_.emplace(*out_, options_);
        }
    }

    /** Whether the root value is complete.
        @return True after the root's last event.
    */
    [[nodiscard]] bool done() const noexcept { return reader_ && reader_->done(); }

    /** Whether the current destination accepts a contiguous octet run. */
    [[nodiscard]] bool accepts_bytes() const noexcept {
        return reader_ && reader_->accepts_bytes();
    }

    /** Offer one event to the typed reader.
        @param e Generic event.
        @param ec Set on failure.
        @return The reader's flow.
    */
    wire::flow operator()(wire::event const& e, boost::system::error_code& ec) {
        if (!reader_) {
            ec = make_error_code(errc::invalid_argument);
            return wire::flow::next;
        }
        return (*reader_)(e, ec);
    }
};

}  // namespace detail

}  // namespace webcpp::data_formats::ubjson::adapters

namespace webcpp::data_formats::ubjson {

/** An incremental parser that fills an application destination directly.

    Pass a pointer to the destination, and optionally wire::project_options,
    after the parser options: `parser_for<T> p(options, &out)`. Input can be
    split anywhere; strings and keys are assembled in the destination and no
    index is built. A root sequence or map is cleared at the root's first
    event and receives complete entries one at a time, so a failure can
    leave a prefix; a record or scalar root is assigned only when complete.
    reset() reads the next root into the same destination. Errors keep the
    UBJSON codes.
    @tparam T Destination type.
*/
template <adapters::destination T>
using parser_for = basic_parser<adapters::wire_handler<adapters::detail::typed_visitor<T>>>;

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_HANDLER_HPP
