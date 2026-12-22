// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_BASIC_PARSER_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_BASIC_PARSER_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/detail/machine.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <boost/system/error_code.hpp>

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

namespace webcpp::data_formats::message_pack {

/** A handler that receives every native event unchanged.

    When a handler declares `bool on_event(event const&, error_code&)` the
    parser calls it instead of the named callbacks, with full information:
    wire formats, positions, depths and offsets.
    @tparam H Handler type.
*/
template <class H>
concept event_handler = requires(H& h, event const& e, boost::system::error_code& ec) {
    { h.on_event(e, ec) } -> std::convertible_to<bool>;
};

/** Deliver incremental MessagePack events to a handler without building a value.

    The parser owns its handler and steps the library's single recognizer.
    Each call of write_some consumes what it can of a fragment of any size,
    including zero, and stops at the end of one complete root, leaving any
    suffix to the caller. Callback arguments are borrowed only for the
    duration of the callback. The first failure is sticky until reset() and
    is reported by every later write.

    A handler either declares `on_event` (see event_handler) or the named
    callbacks below, each returning true to continue; returning false, or
    setting the error code, stops the parser with that code or with
    handler_error:

    - `on_document_begin(ec)` and `on_document_end(ec)` around one root;
    - `on_nil(ec)`, `on_bool(bool, ec)`;
    - `on_int64(std::int64_t, ec)` for negative integers and
      `on_uint64(std::uint64_t, ec)` for the others, from any width;
    - `on_float32(float, ec)` and `on_float64(double, ec)` with exact bits;
    - `on_str_part(std::string_view, n, ec)` and `on_str(std::string_view, n,
      ec)`, where n counts the payload bytes delivered so far, including this
      fragment; str bytes are not validated as UTF-8;
    - `on_bin_part(byte_view, n, ec)` and `on_bin(byte_view, n, ec)`;
    - `on_ext_part(std::int8_t, byte_view, n, ec)` and `on_ext(std::int8_t,
      byte_view, n, ec)`;
    - `on_array_begin(std::uint32_t, ec)`, `on_array_end(std::uint32_t, ec)`,
      `on_map_begin(std::uint32_t, ec)` and `on_map_end(std::uint32_t, ec)`
      with the declared element or pair count.

    Optional size callbacks `on_str_size(std::uint32_t, ec)`,
    `on_bin_size(std::uint32_t, ec)` and `on_ext_size(std::int8_t,
    std::uint32_t, ec)` are detected and called once before the first
    fragment of a value. An exception that escapes a callback leaves the
    parser unusable until reset(): the next write reports invalid_state.

    A write with `more` false tells the recognizer that no byte follows, so
    a declared length or count that the remaining bytes cannot satisfy fails
    at its header, as with the cursor and the views. A fragment that is not
    final cannot be judged that way, so malformed input that arrives in
    fragments may report a later first error; acceptance never differs.

    @tparam Handler Receiver of the callbacks.
*/
template <class Handler>
class basic_parser {
    using code = boost::system::error_code;

    Handler handler_;
    detail::machine machine_;
    code error_;
    std::size_t error_offset_{};
    bool started_{};
    bool done_{};
    bool busy_{};

    template <class Part, class Whole, class Data>
    static bool fragment(event const& e, Data data, code& ec, Part&& part, Whole&& whole) {
        auto const n = static_cast<std::size_t>(e.fragment_offset) + data.size();
        return e.partial ? part(data, n, ec) : whole(data, n, ec);
    }

    bool named_str(event const& e, code& ec) {
        auto& h = handler_;
        if constexpr (requires { h.on_str_size(std::uint32_t{}, ec); }) {
            if (e.fragment_offset == 0 && (!h.on_str_size(e.size, ec) || ec)) {
                return false;
            }
        }
        return fragment(
            e, as_text(e.data), ec,
            [&](std::string_view s, std::size_t n, code& c) { return h.on_str_part(s, n, c); },
            [&](std::string_view s, std::size_t n, code& c) { return h.on_str(s, n, c); });
    }

    bool named_bin(event const& e, code& ec) {
        auto& h = handler_;
        if constexpr (requires { h.on_bin_size(std::uint32_t{}, ec); }) {
            if (e.fragment_offset == 0 && (!h.on_bin_size(e.size, ec) || ec)) {
                return false;
            }
        }
        return fragment(
            e, e.data, ec,
            [&](byte_view b, std::size_t n, code& c) { return h.on_bin_part(b, n, c); },
            [&](byte_view b, std::size_t n, code& c) { return h.on_bin(b, n, c); });
    }

    bool named_ext(event const& e, code& ec) {
        auto& h = handler_;
        if constexpr (requires { h.on_ext_size(std::int8_t{}, std::uint32_t{}, ec); }) {
            if (e.fragment_offset == 0 && (!h.on_ext_size(e.ext_type, e.size, ec) || ec)) {
                return false;
            }
        }
        return fragment(
            e, e.data, ec,
            [&](byte_view b, std::size_t n, code& c) { return h.on_ext_part(e.ext_type, b, n, c); },
            [&](byte_view b, std::size_t n, code& c) { return h.on_ext(e.ext_type, b, n, c); });
    }

    bool named(event const& e, code& ec) {
        auto& h = handler_;
        switch (e.kind) {
            case event_kind::nil: return h.on_nil(ec);
            case event_kind::boolean: return h.on_bool(e.bits != 0, ec);
            case event_kind::integer:
                if (e.negative) {
                    return h.on_int64(static_cast<std::int64_t>(e.bits), ec);
                }
                return h.on_uint64(e.bits, ec);
            case event_kind::floating:
                if (e.format == format::float32) {
                    return h.on_float32(std::bit_cast<float>(static_cast<std::uint32_t>(e.bits)),
                                        ec);
                }
                return h.on_float64(std::bit_cast<double>(e.bits), ec);
            case event_kind::str: return named_str(e, ec);
            case event_kind::bin: return named_bin(e, ec);
            case event_kind::ext: return named_ext(e, ec);
            case event_kind::begin_array: return h.on_array_begin(e.size, ec);
            case event_kind::end_array: return h.on_array_end(e.size, ec);
            case event_kind::begin_map: return h.on_map_begin(e.size, ec);
            case event_kind::end_map: return h.on_map_end(e.size, ec);
        }
        return false;
    }

    // Deliver one callback; a refusal or an error code stops the parser.
    template <class F>
    bool call(std::size_t offset, F&& f) {
        code ec;
        busy_ = true;
        bool const ok = f(ec);
        busy_ = false;
        if (ok && !ec) {
            return true;
        }
        error_ = ec ? ec : make_error_code(errc::handler_error);
        error_offset_ = offset;
        return false;
    }

    bool deliver(event const& e) {
        return call(e.offset, [&](code& ec) {
            if constexpr (event_handler<Handler>) {
                return static_cast<bool>(handler_.on_event(e, ec));
            } else {
                return named(e, ec);
            }
        });
    }

    bool document_begin() {
        if constexpr (event_handler<Handler>) {
            return true;
        } else {
            return call(machine_.position(),
                        [&](code& ec) { return handler_.on_document_begin(ec); });
        }
    }

    bool document_end() {
        if constexpr (event_handler<Handler>) {
            return true;
        } else {
            return call(machine_.position(),
                        [&](code& ec) { return handler_.on_document_end(ec); });
        }
    }

    std::size_t failed(std::size_t start, std::size_t size, code& ec) const noexcept {
        ec = error_;
        if (error_offset_ <= start) {
            return 0;
        }
        return (std::min)(error_offset_ - start, size);
    }

public:
    /** Construct a parser whose nesting storage grows up to the depth budget.
        @tparam Args Handler constructor argument types.
        @param options Budgets and policies; a write stops at one root.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    explicit basic_parser(parse_options const& options, Args&&... args)
        : handler_(std::forward<Args>(args)...), machine_(options) {}

    /** Construct a parser that uses only caller nesting storage.
        @tparam Args Handler constructor argument types.
        @param work Frames kept alive, and not shared, as long as the parser.
        @param options Budgets and policies.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    basic_parser(parser_workspace work, parse_options const& options, Args&&... args)
        : handler_(std::forward<Args>(args)...), machine_(options, work) {}

    /** A parser bound to its handler cannot be copied. */
    basic_parser(basic_parser const&) = delete;

    /** A parser bound to its handler cannot be copied. */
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
        @return True after the last callback of a root, until reset().
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The sticky failure.
        @return The first error, or success.
    */
    [[nodiscard]] code last_error() const noexcept { return error_; }

    /** Where the sticky failure was detected.
        @return The absolute offset of the failing token, or of the end of
        the input when a value was expected there; zero without failure.
    */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Bytes consumed since construction or reset().
        @return The absolute offset of the next byte the parser expects.
    */
    [[nodiscard]] std::size_t position() const noexcept { return machine_.position(); }

    /** Forget progress and failures, keeping the handler and the options. */
    void reset() noexcept {
        machine_.reset();
        error_.clear();
        error_offset_ = 0;
        started_ = done_ = busy_ = false;
    }

    /** Stop the parser with a failure that later writes report.
        @param ec The reason; an empty code selects handler_error.
    */
    void fail(code ec) noexcept {
        error_ = ec ? ec : make_error_code(errc::handler_error);
        error_offset_ = machine_.position();
        done_ = false;
    }

    /** Consume a fragment until it is exhausted, the root completes or a failure occurs.
        @param more False when no byte follows this fragment: a value cut
        short is then incomplete.
        @param data Fragment borrowed for this call only.
        @param ec Cleared on success, else the sticky failure.
        @return Bytes consumed; on failure, the bytes of this fragment before
        the failing token.
    */
    std::size_t write_some(bool more, byte_view data, code& ec) {
        if (busy_) {
            fail(make_error_code(errc::invalid_state));
        }
        if (error_ || done_) {
            ec = error_;
            return 0;
        }
        auto const start = machine_.position();
        if (!started_) {
            started_ = true;
            if (!document_begin()) {
                return failed(start, data.size(), ec);
            }
        }
        std::size_t used = 0;
        for (;;) {
            auto const s = machine_.next(data.subspan(used), !more);
            used += s.consumed;
            switch (s.what) {
                case detail::outcome::event:
                    if (!deliver(machine_.current())) {
                        return failed(start, data.size(), ec);
                    }
                    if (s.completes_root) {
                        if (!document_end()) {
                            return failed(start, data.size(), ec);
                        }
                        done_ = true;
                        ec = {};
                        return used;
                    }
                    continue;
                case detail::outcome::need_input: ec = {}; return used;
                case detail::outcome::complete:
                    done_ = true;
                    ec = {};
                    return used;
                case detail::outcome::failed:
                    error_ = make_error_code(machine_.error());
                    error_offset_ = machine_.error_offset();
                    return failed(start, data.size(), ec);
            }
        }
    }

    /** Consume characters, as write_some over bytes.
        @param more False when no byte follows this fragment.
        @param data First character; may be null when size is zero.
        @param size Number of characters, embedded zeroes included.
        @param ec Cleared on success, else the sticky failure.
        @return Bytes consumed.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, code& ec) {
        return write_some(more, (size != 0u) ? as_bytes(std::string_view(data, size)) : byte_view{},
                          ec);
    }

    /** Consume characters and report a standard error code.
        @param more False when no byte follows this fragment.
        @param data First character; may be null when size is zero.
        @param size Number of characters.
        @param ec Cleared on success, else the sticky failure.
        @return Bytes consumed.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, std::error_code& ec) {
        code tmp;
        auto const n = write_some(more, data, size, tmp);
        ec = tmp;
        return n;
    }
};

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_BASIC_PARSER_HPP
