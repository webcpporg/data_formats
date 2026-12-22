// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_BASIC_PARSER_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_BASIC_PARSER_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/machine.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>
#include <webcpp/data_formats/ubjson/workspace.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>
#include <boost/throw_exception.hpp>

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace webcpp::data_formats::ubjson {

/** Deliver incremental UBJSON events to named handler callbacks.

    The design follows Boost.JSON's basic_parser. The parser owns its
    handler and steps the library's single token machine; it never builds a
    value. Each callback returns true to continue, or false (optionally
    setting the error code) to stop with that error. Callback spans expire
    when the callback returns.

    Required callbacks, each taking a trailing `boost::system::error_code&`:
    `on_document_begin()`, `on_document_end()`, `on_null()`, `on_bool(bool)`,
    `on_integer(std::int64_t, marker)`, `on_float32(float)`,
    `on_float64(double)`, `on_char(char)`, the string pair
    `on_string_part(std::string_view, std::size_t)` and
    `on_string(std::string_view, std::size_t)`, the same pair for `on_key`
    and for `on_high_precision` (number text), and
    `on_array_begin(container_header)`, `on_array_end(std::size_t)`,
    `on_object_begin(container_header)`, `on_object_end(std::size_t)`. The
    size argument of a fragment callback is the number of bytes delivered so
    far, counting this fragment; an end callback receives the element or pair
    count. Optional callbacks, detected with `requires`: `on_string_size`,
    `on_key_size` and `on_high_precision_size` (the total length, before the
    first fragment) and `on_noop()`.

    A handler may instead receive the machine's native events unchanged:
    when it declares `on_event(event const&, boost::system::error_code&)`,
    that callback receives every event, no-op bytes included, with offsets,
    position and depth, and no named value callback is called;
    `on_document_begin` and `on_document_end` still are. The generic Wire
    bridge (adapters::wire_handler) is such a handler.

    A handler with `accepts_bytes()`, `on_bytes(data, offset, depth, ec)` and
    `paused()` may request a run of optimized uint8 array elements in one
    callback. The array's begin and end callbacks are unchanged.

    A handler that declares `bool paused() const` can suspend a write after
    an event: when it returns true after a successful callback, write_some
    returns the bytes consumed so far without error, and a later call with
    the rest of the input resumes with the next event. A completed root
    always ends the write.

    A write consumes at most one root: the completed root leaves any suffix,
    including no-op bytes, to the caller. The first error is sticky until
    reset() or fail(). Exceptions thrown by callbacks propagate; reset the
    parser before reusing it after one.
    @tparam Handler Receiver of the named callbacks or of native events.
*/
template <class Handler>
class basic_parser {
    using code = boost::system::error_code;

    Handler handler_;
    detail::machine machine_;
    code error_;
    std::size_t error_offset_{};
    bool begun_{};
    bool done_{};

    bool fragment(event const& e, code& ec, bool const sized_first) {
        auto const text = as_text(e.data);
        auto const so_far = static_cast<std::size_t>(e.end - e.payload);
        switch (e.kind) {
            case event_kind::string:
                if constexpr (requires { handler_.on_string_size(std::size_t{}, ec); }) {
                    if (sized_first &&
                        !handler_.on_string_size(static_cast<std::size_t>(e.length), ec)) {
                        return false;
                    }
                }
                return e.partial ? handler_.on_string_part(text, so_far, ec)
                                 : handler_.on_string(text, so_far, ec);
            case event_kind::key:
                if constexpr (requires { handler_.on_key_size(std::size_t{}, ec); }) {
                    if (sized_first &&
                        !handler_.on_key_size(static_cast<std::size_t>(e.length), ec)) {
                        return false;
                    }
                }
                return e.partial ? handler_.on_key_part(text, so_far, ec)
                                 : handler_.on_key(text, so_far, ec);
            default:
                if constexpr (requires { handler_.on_high_precision_size(std::size_t{}, ec); }) {
                    if (sized_first &&
                        !handler_.on_high_precision_size(static_cast<std::size_t>(e.length), ec)) {
                        return false;
                    }
                }
                return e.partial ? handler_.on_high_precision_part(text, so_far, ec)
                                 : handler_.on_high_precision(text, so_far, ec);
        }
    }

    bool deliver(event const& e, code& ec) {
        if constexpr (requires { handler_.on_event(e, ec); }) {
            return handler_.on_event(e, ec);
        } else {
            return deliver_named(e, ec);
        }
    }

    bool deliver_named(event const& e, code& ec) {
        switch (e.kind) {
            case event_kind::null: return handler_.on_null(ec);
            case event_kind::boolean: return handler_.on_bool(e.integer != 0, ec);
            case event_kind::integer: return handler_.on_integer(e.integer, e.type, ec);
            case event_kind::floating:
                if (e.type == marker::float32) {
                    return handler_.on_float32(
                        std::bit_cast<float>(static_cast<std::uint32_t>(e.bits)), ec);
                }
                return handler_.on_float64(std::bit_cast<double>(e.bits), ec);
            case event_kind::character: return handler_.on_char(static_cast<char>(e.integer), ec);
            case event_kind::string:
            case event_kind::key:
            case event_kind::high_precision: return fragment(e, ec, e.first());
            case event_kind::array_begin:
                return handler_.on_array_begin(
                    container_header{
                        .count = e.counted ? std::optional<std::uint64_t>(e.length) : std::nullopt,
                        .type = e.element_type,
                    },
                    ec);
            case event_kind::array_end:
                return handler_.on_array_end(static_cast<std::size_t>(e.length), ec);
            case event_kind::object_begin:
                return handler_.on_object_begin(
                    container_header{
                        .count = e.counted ? std::optional<std::uint64_t>(e.length) : std::nullopt,
                        .type = e.element_type,
                    },
                    ec);
            case event_kind::object_end:
                return handler_.on_object_end(static_cast<std::size_t>(e.length), ec);
            case event_kind::noop:
                // The else keeps MSVC from finding the second return unreachable (C4702)
                // in a handler that declares on_noop.
                if constexpr (requires { handler_.on_noop(ec); }) {
                    return handler_.on_noop(ec);
                } else {
                    return true;
                }
        }
        return true;
    }

    std::size_t refuse(code ec, std::size_t at, std::size_t consumed, code& out) {
        error_ = ec ? ec : make_error_code(errc::handler_error);
        error_offset_ = at;
        out = error_;
        return consumed;
    }

    // Offer a block only when the active conversion explicitly requests it.
    bool offer_bytes(byte_view data, std::size_t& used, code& ec) {
        if constexpr (requires {
                          { handler_.accepts_bytes() } -> std::convertible_to<bool>;
                          { handler_.on_bytes(data, used, used, ec) } -> std::convertible_to<bool>;
                          { handler_.paused() } -> std::convertible_to<bool>;
                      }) {
            if (!handler_.accepts_bytes()) {
                return false;
            }
            auto const offset = machine_.offset();
            auto const n = machine_.take_bytes(data.size() - used);
            if (n == 0) {
                return false;
            }
            code hc;
            auto const run = data.subspan(used, n);
            used += n;
            if (!handler_.on_bytes(run, offset, machine_.depth(), hc) || hc) {
                refuse(hc, offset, used, ec);
                return true;
            }
            return handler_.paused();
        } else {
            return false;
        }
    }

    // After one step of the machine: the bytes to report when write_some returns
    // there, or nothing to step again.
    std::optional<std::size_t> after_step(detail::machine::status result, bool more,
                                          std::size_t used, code& ec) {
        switch (result) {
            case detail::machine::status::failed:
                error_ = machine_.error();
                error_offset_ = machine_.error_offset();
                ec = error_;
                return used;
            case detail::machine::status::need_input:
                if (!more) {
                    return refuse(make_error_code(errc::incomplete), machine_.offset(), used, ec);
                }
                return used;
            case detail::machine::status::complete:
            case detail::machine::status::event: break;
        }
        if (result == detail::machine::status::event) {
            code hc;
            auto const& e = machine_.current();
            if (!deliver(e, hc) || hc) {
                return refuse(hc, e.begin, used, ec);
            }
        }
        if (machine_.done()) {
            code hc;
            if (!handler_.on_document_end(hc) || hc) {
                return refuse(hc, machine_.offset(), used, ec);
            }
            done_ = true;
            return used;
        }
        if constexpr (requires {
                          { std::as_const(handler_).paused() } -> std::convertible_to<bool>;
                      }) {
            if (result == detail::machine::status::event && handler_.paused()) {
                return used;
            }
        }
        return std::nullopt;
    }

public:
    /** Construct a parser whose nesting storage grows on demand.
        @tparam Args Types of the handler constructor arguments.
        @param options Budgets of each root.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    explicit basic_parser(parse_options const& options, Args&&... args)
        : handler_(std::forward<Args>(args)...), machine_(options.limits) {}

    /** Construct a parser that nests only in caller storage.
        @tparam Args Types of the handler constructor arguments.
        @param work Frames kept alive for the parser's lifetime, across resets.
        @param options Budgets of each root.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    basic_parser(parser_workspace work, parse_options const& options, Args&&... args)
        : handler_(std::forward<Args>(args)...), machine_(options.limits, work) {}

    /** A parser bound to its handler cannot be copied. */
    basic_parser(basic_parser const&) = delete;
    /** A parser bound to its handler cannot be copy-assigned. */
    basic_parser& operator=(basic_parser const&) = delete;

    /** Access the handler.
        @return A reference valid until the parser is destroyed.
    */
    [[nodiscard]] Handler& handler() noexcept { return handler_; }

    /** Inspect the handler.
        @return A reference valid until the parser is destroyed.
    */
    [[nodiscard]] Handler const& handler() const noexcept { return handler_; }

    /** Whether one root is complete.
        @return True after on_document_end succeeded, until reset.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The sticky failure.
        @return The first error, or success.
    */
    [[nodiscard]] code last_error() const noexcept { return error_; }

    /** Absolute offset of the sticky failure.
        @return The offset of the offending byte, or of the end of a truncated input.
    */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Absolute offset of the next byte the parser expects.
        @return Bytes consumed since construction or reset.
    */
    [[nodiscard]] std::size_t offset() const noexcept { return machine_.offset(); }

    /** Start over for a new root, keeping the handler and storage. */
    void reset() noexcept {
        machine_.reset();
        error_.clear();
        error_offset_ = 0;
        begun_ = done_ = false;
    }

    /** Store a failure, refusing further input until reset.
        @param ec The reason; an empty code selects handler_error.
    */
    void fail(code ec) noexcept {
        error_ = ec ? ec : make_error_code(errc::handler_error);
        error_offset_ = machine_.offset();
        done_ = false;
    }

    /** Consume input up to the end of one root.
        @param more False when this is the last input.
        @param data Bytes borrowed only during the call.
        @param ec The first failure of this call or the stored one, cleared on success.
        @return Bytes consumed, including those of an event a callback refused.
    */
    std::size_t write_some(bool more, byte_view data, code& ec) {
        ec.clear();
        if (error_) {
            ec = error_;
            return 0;
        }
        if (done_) {
            return 0;
        }
        if (!begun_) {
            code hc;
            if (!handler_.on_document_begin(hc) || hc) {
                return refuse(hc, machine_.offset(), 0, ec);
            }
            begun_ = true;
        }
        std::size_t used = 0;
        for (;;) {
            if (offer_bytes(data, used, ec)) {
                return used;
            }
            auto const s = machine_.next(data.subspan(used), !more);
            used += s.consumed;
            if (auto const stop = after_step(s.result, more, used, ec)) {
                return *stop;
            }
        }
    }

    /** Consume characters up to the end of one root.
        @param more False when this is the last input.
        @param data Characters borrowed only during the call.
        @param size Number of characters.
        @param ec The first failure or the stored one, cleared on success.
        @return Bytes consumed.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, code& ec) {
        return write_some(
            more, as_bytes((size != 0u) ? std::string_view(data, size) : std::string_view{}), ec);
    }

    /** Consume characters, reporting a standard error code.
        @param more False when this is the last input.
        @param data Characters borrowed only during the call.
        @param size Number of characters.
        @param ec The first failure or the stored one, cleared on success.
        @return Bytes consumed.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, std::error_code& ec) {
        code tmp;
        auto const n = write_some(more, data, size, tmp);
        ec = tmp;
        return n;
    }

#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    /** Consume input, throwing boost::system::system_error on failure.
        @param more False when this is the last input.
        @param data Bytes borrowed only during the call.
        @return Bytes consumed.
    */
    std::size_t write_some(bool more, byte_view data) {
        code ec;
        auto const n = write_some(more, data, ec);
        if (ec) {
            boost::throw_exception(boost::system::system_error(ec), BOOST_CURRENT_LOCATION);
        }
        return n;
    }
#endif
};

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_BASIC_PARSER_HPP
