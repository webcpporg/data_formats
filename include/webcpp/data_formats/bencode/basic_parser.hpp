// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_BASIC_PARSER_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_BASIC_PARSER_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <algorithm>
#include <boost/container/vector.hpp>
#include <cstddef>
#include <new>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <webcpp/data_formats/bencode/detail/integer_projection.hpp>
#include <webcpp/data_formats/bencode/detail/reader.hpp>

namespace webcpp::data_formats::bencode::detail {

/** Dispatch grammar events to the named callbacks of the parser's handler. */
template <class Handler>
struct named_events {
    /** Handler owned by the enclosing parser. */
    Handler& h;
    /** Numeric conversion state for the current integer. */
    integer_projection<Handler> integer{h};
    /** Declared byte count used to recognize the final payload fragment. */
    std::size_t length{};

    /** Reusable nesting storage for a parser without caller-supplied frames. */
    boost::container::vector<be::parser_frame> frames{};

    /** Whether a shortage of caller-supplied frames must stop the parse. */
    bool fixed_frames{};

    /** Expand the nesting stack or report that the workspace is exhausted. */
    be::result<std::span<be::parser_frame>> grow_frames(std::size_t count) {
        if (fixed_frames) {
            return be::fail(be::errc::workspace_exhausted);
        }
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        try {
#endif
            frames.resize(count);
            return std::span<be::parser_frame>(frames.data(), frames.size());
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return be::fail(be::errc::allocation_failure);
        } catch (std::length_error const&) {
            return be::fail(be::errc::size_limit_exceeded);
        }
#endif
    }

    /** Attach the handler's error code to the position of the rejected item. */
    static be::diagnostic error(error_code ec, std::size_t start) {
        auto d = be::fail(be::errc::handler_error, start, be::stage::handler);
        d.cause = ec;
        return d;
    }

    /** Check the key limit and deliver the optional length notification. */
    be::result<void> start_key(std::size_t size, std::size_t start) {
        if (size > Handler::max_key_size) {
            return be::fail(be::errc::size_limit_exceeded, start);
        }
        if constexpr (requires(error_code& ec) { h.on_key_size(size, ec); }) {
            error_code ec;
            if (!h.on_key_size(size, ec) || ec) {
                return error(ec, start);
            }
        }
        return {};
    }

    /** Deliver one event and stop on a rejected callback or an error code. */
    be::result<be::flow> operator()(be::event const& e) {
        using enum be::event_kind;
        error_code ec;
        bool ok = true;
        switch (e.type) {
            case document_begin: ok = h.on_document_begin(ec); break;
            case document_end: ok = h.on_document_end(ec); break;
            case dictionary_begin: ok = h.on_dictionary_begin(ec); break;
            case dictionary_end: ok = h.on_dictionary_end(e.count, ec); break;
            case array_begin: ok = h.on_array_begin(ec); break;
            case array_end: ok = h.on_array_end(e.count, ec); break;
            case key: {
                auto const n = e.end - e.payload;
                ok = n == e.count ? h.on_key(e.data, n, ec) : h.on_key_part(e.data, n, ec);
                break;
            }
            case bytes_begin:
                length = e.count;
                if (length > Handler::max_bytes_size) {
                    return be::fail(be::errc::size_limit_exceeded, e.begin);
                }
                if constexpr (requires { h.on_bytes_size(length, ec); }) {
                    ok = h.on_bytes_size(length, ec);
                }
                break;
            case bytes_part: {
                auto const n = e.end - e.payload;
                ok = n == length ? h.on_bytes(e.data, n, ec) : h.on_bytes_part(e.data, n, ec);
                break;
            }
            case bytes_end:
                if (length == 0) {
                    ok = h.on_bytes({}, 0, ec);
                }
                break;
            case integer_begin:
            case integer_part:
            case integer_end: return integer(e);
        }
        if (!ok || ec) {
            return error(ec, e.begin);
        }
        return be::flow::next;
    }
};

}  // namespace webcpp::data_formats::bencode::detail

namespace webcpp::data_formats::bencode {

/** Deliver incremental Bencode events without constructing a value.

    The parser owns its handler. All callback spans expire at callback return.
    Writes stop at one complete root. The caller owns any remaining suffix.
    The stored error persists until reset() or an explicit fail(ec).
    Keys reach the handler in their input order. The handler owns any check
    for duplicates or ordering. A handler may require strict length spelling
    even in inspection mode by defining require_canonical_lengths as true.

    @tparam Handler Receiver of the named callbacks and provider of static size limits.
*/
template <class Handler>
class basic_parser {
    using code = boost::system::error_code;
    using adapter = detail::named_events<Handler>;
    Handler handler_;
    adapter events_;
    detail::reader<adapter, false, true> reader_;
    code error_;
    bool done_{};

    static parse_options bounded(parse_options opts) {
        opts.mode = framing::prefix;
        if constexpr (requires { Handler::require_canonical_lengths; }) {
            if constexpr (Handler::require_canonical_lengths) {
                opts.policy = parsing_mode::strict;
            }
        }
        auto& l = opts.limits;
        l.max_array_elements = (std::min)(l.max_array_elements, Handler::max_array_size);
        l.max_dictionary_entries =
            (std::min)(l.max_dictionary_entries, Handler::max_dictionary_size);
        l.max_integer_digits = (std::min)(l.max_integer_digits, Handler::max_integer_digits);
        l.max_string_size = (std::min)(l.max_string_size,
                                       (std::max)(Handler::max_bytes_size, Handler::max_key_size));
        return opts;
    }

public:
    /** Construct a parser that grows its nesting stack on demand.
        @tparam Args Types of the handler constructor arguments.
        @param opts Input limits and length policy. Each write stops at one root.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    explicit basic_parser(parse_options const& opts, Args&&... args)
        : handler_(std::forward<Args>(args)...),
          events_{handler_},
          reader_(events_, bounded(opts), {}) {}

    /** Use caller storage for nesting with no fallback on exhaustion.

        Named events forward keys and require no key scratch storage.

        @tparam Args Types of the handler constructor arguments.
        @param work Exclusive frame storage kept alive through all resets and destruction.
        @param opts Input limits and length policy. Each write stops at one root.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    basic_parser(parser_workspace work, parse_options const& opts, Args&&... args)
        : handler_(std::forward<Args>(args)...),
          events_{handler_},
          reader_(events_, bounded(opts), work) {
        events_.fixed_frames = true;
    }

    /** A parser bound to its handler cannot be copied. */
    basic_parser(basic_parser const&) = delete;
    /** A parser bound to its handler cannot be copy-assigned. */
    basic_parser& operator=(basic_parser const&) = delete;

    /** Access the parser's handler.
        @return A mutable reference valid across resets until parser destruction.
    */
    Handler& handler() noexcept { return handler_; }

    /** Inspect the parser's handler.
        @return A const reference valid across resets until parser destruction.
    */
    [[nodiscard]] Handler const& handler() const noexcept { return handler_; }

    /** Check whether one root has completed.
        @return True after the handler accepts the final callback, until failure or reset.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** Inspect the stored failure.
        @return The active error code, or success while pending and after completion.
    */
    [[nodiscard]] code last_error() const noexcept { return error_; }

    /** Retain temporary capacity and the user-supplied handler. */
    void reset() noexcept {
        reader_.reset();
        events_.length = 0;
        done_ = false;
        error_.clear();
    }

    /** Replace the current error, preventing further consumption until reset.
        @param ec Reason for failure. An empty code selects handler_error.
    */
    void fail(code ec) noexcept {
        error_ = ec ? ec : make_error_code(errc::handler_error);
        done_ = false;
    }

    /** Consume at most one root from the supplied fragment.
        @param more False if this is the last available input.
        @param data Input borrowed only until this call returns.
        @param size Byte count, including any embedded zero bytes.
        @param ec First failure during this write or the stored failure, cleared on success.
        @return Bytes consumed from this call, including bytes delivered to a rejecting callback.
        @pre data points to at least size bytes when size is nonzero.
        @pre A callback must not reenter or reset the parser.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, code& ec) {
        if (error_ || done_) {
            ec = error_;
            return 0;
        }
        auto const input = size != 0 ? std::string_view(data, size) : std::string_view{};
        auto step = reader_.consume(as_bytes(input), !more);
        if (!step) {
            auto const& d = step.error();
            fail(d.cause ? d.cause : make_error_code(d.code));
            ec = error_;
            return d.consumed;
        }
        done_ = !error_ && step->status == parse_status::item_complete;
        ec = error_;
        return step->consumed;
    }

    /** Read one prefix and report errors through a standard error code.
        @param more False if this is the last available input.
        @param data Input borrowed only until this call returns.
        @param size Byte count, including any embedded zero bytes.
        @param ec Stored or newly encountered failure, cleared on success.
        @return Bytes consumed in this call, leaving any suffix to the caller.
        @pre data points to at least size bytes when size is nonzero.
        @pre A callback must not reenter or reset the parser.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, std::error_code& ec) {
        code tmp;
        auto const n = write_some(more, data, size, tmp);
        ec = tmp;
        return n;
    }
};
}  // namespace webcpp::data_formats::bencode

#endif
