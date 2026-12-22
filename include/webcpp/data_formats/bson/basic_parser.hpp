// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_BASIC_PARSER_HPP
#define WEBCPP_DATA_FORMATS_BSON_BASIC_PARSER_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/detail/machine.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/events.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::bson {

/** Deliver incremental BSON events to named handler callbacks.

    The parser owns its handler and loops the shared recognizer over each
    fragment, so input may be split at any byte. A write stops at the end of
    one root document and returns the bytes it consumed; any suffix belongs
    to the caller. The first error is kept until reset() or fail().

    Handler callbacks each take a trailing `boost::system::error_code&` and
    return bool; returning false, or setting the code, stops the parser with
    that code (handler_error when the code is clear):

    | Callback | Called for |
    |---|---|
    | `on_document_begin(std::size_t length, ec)` | the root, an embedded document or a scope |
    | `on_document_end(std::size_t count, ec)` | its end, with its element count |
    | `on_array_begin(std::size_t length, ec)`, `on_array_end(std::size_t count, ec)` | an array |
    | `on_key_part(std::string_view, ec)`, `on_key(std::string_view, ec)` | an element name |
    | `on_double(double, ec)`, `on_int32(std::int32_t, ec)`, `on_int64(std::int64_t, ec)` | numbers |
    | `on_bool(bool, ec)`, `on_null(ec)`, `on_undefined(ec)`, `on_min_key(ec)`, `on_max_key(ec)` | valueless and boolean values |
    | `on_datetime(std::int64_t, ec)`, `on_timestamp(timestamp, ec)` | times |
    | `on_object_id(object_id const&, ec)`, `on_decimal128(decimal128 const&, ec)` | fixed-width values |
    | `on_string_part`, `on_string`, `on_javascript_part`, `on_javascript`, `on_symbol_part`, `on_symbol` `(std::string_view, ec)` | text; the code of a code with scope uses the javascript callbacks |
    | `on_binary_part(byte_view, std::uint8_t subtype, ec)`, `on_binary(byte_view, std::uint8_t subtype, ec)` | binary data |
    | `on_regex_pattern_part`, `on_regex_pattern`, `on_regex_options_part`, `on_regex_options` `(std::string_view, ec)` | a regex |
    | `on_db_pointer_namespace_part`, `on_db_pointer_namespace` `(std::string_view, ec)`, `on_db_pointer_id(object_id const&, ec)` | a DBPointer |
    | `on_code_with_scope_begin(std::size_t length, ec)`, `on_code_with_scope_end(ec)` | a code with scope, around its code and scope |

    A `_part` callback receives a fragment and more follow; the callback
    without the suffix receives the last fragment, which may be empty.
    Optional callbacks, detected with `requires`: `on_text_size(element_type,
    std::size_t, ec)` before the first fragment of a string, code, symbol or
    namespace, `on_binary_size(std::size_t, std::uint8_t subtype, ec)`
    before the first fragment of binary data, and `on_reset() noexcept`,
    called by reset(). A new root starts only after construction or reset(),
    so a handler that keeps state per root (nesting, a partial value) clears
    it in on_reset() and begins every root clean, whether the previous root
    completed, failed or was abandoned. Fragments are provisional: a later
    error invalidates everything delivered for the document.
    @tparam Handler Receiver of the named callbacks.
*/
template <class Handler>
class basic_parser {
    using code = boost::system::error_code;

    Handler handler_;
    detail::machine machine_;
    code error_;
    std::size_t error_offset_{};
    bool done_{};

    bool deliver_text(event const& e, code& ec) {
        auto const s = e.text();
        if constexpr (requires { handler_.on_text_size(e.type, e.length, ec); }) {
            if (e.delivered == 0 && (!handler_.on_text_size(e.type, e.length, ec) || ec)) {
                return false;
            }
        }
        if (e.kind == event_kind::db_pointer_namespace) {
            return e.partial ? handler_.on_db_pointer_namespace_part(s, ec)
                             : handler_.on_db_pointer_namespace(s, ec);
        }
        switch (e.type) {
            case element_type::string:
                return e.partial ? handler_.on_string_part(s, ec) : handler_.on_string(s, ec);
            case element_type::symbol:
                return e.partial ? handler_.on_symbol_part(s, ec) : handler_.on_symbol(s, ec);
            default:
                return e.partial ? handler_.on_javascript_part(s, ec)
                                 : handler_.on_javascript(s, ec);
        }
    }

    bool deliver_scalar(event const& e, code& ec) {
        switch (e.type) {
            case element_type::float64: return handler_.on_double(e.number(), ec);
            case element_type::undefined: return handler_.on_undefined(ec);
            case element_type::object_id: return handler_.on_object_id(e.object_id(), ec);
            case element_type::boolean: return handler_.on_bool(e.boolean(), ec);
            case element_type::datetime: return handler_.on_datetime(e.int64(), ec);
            case element_type::null: return handler_.on_null(ec);
            case element_type::int32: return handler_.on_int32(e.int32(), ec);
            case element_type::timestamp: return handler_.on_timestamp(e.timestamp(), ec);
            case element_type::int64: return handler_.on_int64(e.int64(), ec);
            case element_type::decimal128: return handler_.on_decimal128(e.decimal128(), ec);
            case element_type::min_key: return handler_.on_min_key(ec);
            default: return handler_.on_max_key(ec);
        }
    }

    bool deliver(event const& e, code& ec) {
        switch (e.kind) {
            case event_kind::document_begin: return handler_.on_document_begin(e.length, ec);
            case event_kind::document_end: return handler_.on_document_end(e.value, ec);
            case event_kind::array_begin: return handler_.on_array_begin(e.length, ec);
            case event_kind::array_end: return handler_.on_array_end(e.value, ec);
            case event_kind::key:
                return e.partial ? handler_.on_key_part(e.text(), ec)
                                 : handler_.on_key(e.text(), ec);
            case event_kind::scalar: return deliver_scalar(e, ec);
            case event_kind::text:
            case event_kind::db_pointer_namespace: return deliver_text(e, ec);
            case event_kind::binary:
                if constexpr (requires { handler_.on_binary_size(e.length, e.subtype, ec); }) {
                    if (e.delivered == 0 &&
                        (!handler_.on_binary_size(e.length, e.subtype, ec) || ec)) {
                        return false;
                    }
                }
                return e.partial ? handler_.on_binary_part(e.data, e.subtype, ec)
                                 : handler_.on_binary(e.data, e.subtype, ec);
            case event_kind::regex_pattern:
                return e.partial ? handler_.on_regex_pattern_part(e.text(), ec)
                                 : handler_.on_regex_pattern(e.text(), ec);
            case event_kind::regex_options:
                return e.partial ? handler_.on_regex_options_part(e.text(), ec)
                                 : handler_.on_regex_options(e.text(), ec);
            case event_kind::db_pointer_id: return handler_.on_db_pointer_id(e.object_id(), ec);
            case event_kind::code_with_scope_begin:
                return handler_.on_code_with_scope_begin(e.length, ec);
            case event_kind::code_with_scope_end: return handler_.on_code_with_scope_end(ec);
        }
        return true;
    }

public:
    /** Construct a parser whose nesting beyond 16 levels uses the default resource.
        @tparam Args Types of the handler constructor arguments.
        @param options Limits and policies.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    explicit basic_parser(parse_options const& options, Args&&... args)
        : handler_(std::forward<Args>(args)...),
          machine_(options, std::pmr::get_default_resource()) {}

    /** Construct a parser whose nesting beyond 16 levels uses a resource.
        @tparam Args Types of the handler constructor arguments.
        @param resource Non-null resource that outlives the parser.
        @param options Limits and policies.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    basic_parser(std::pmr::memory_resource* resource, parse_options const& options, Args&&... args)
        : handler_(std::forward<Args>(args)...), machine_(options, resource) {}

    /** A parser owns its handler and state and is not copyable. */
    basic_parser(basic_parser const&) = delete;
    /** A parser owns its handler and state and is not assignable. */
    basic_parser& operator=(basic_parser const&) = delete;

    /** The handler.
        @return A reference valid until the parser is destroyed.
    */
    [[nodiscard]] Handler& handler() noexcept { return handler_; }

    /** The handler.
        @return A reference valid until the parser is destroyed.
    */
    [[nodiscard]] Handler const& handler() const noexcept { return handler_; }

    /** Whether one root document is complete.
        @return True after its final callback succeeded, until reset.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The stored failure.
        @return The first error, or a clear code.
    */
    [[nodiscard]] code last_error() const noexcept { return error_; }

    /** The absolute offset of the stored failure.
        @return The offset documented for the error code, or the offset of the
        event a handler rejected.
    */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Bytes consumed since construction or reset.
        @return The absolute offset of the next byte the parser expects.
    */
    [[nodiscard]] std::size_t position() const noexcept { return machine_.position(); }

    /** Forget the input, the failure and completion; keep the handler.

        A handler providing `on_reset() noexcept` is told, so it can forget
        the state of the previous root.
    */
    void reset() noexcept {
        machine_.reset();
        error_.clear();
        error_offset_ = 0;
        done_ = false;
        if constexpr (requires { handler_.on_reset(); }) {
            static_assert(noexcept(handler_.on_reset()), "on_reset() must be noexcept");
            handler_.on_reset();
        }
    }

    /** Stop the parser with an error until reset.
        @param ec Reason; a clear code selects handler_error.
    */
    void fail(code ec) noexcept {
        error_ = ec ? ec : make_error_code(errc::handler_error);
        error_offset_ = machine_.position();
        done_ = false;
    }

    /** Consume input up to the end of one root document.
        @param more False when this is the last input.
        @param data Input, borrowed only during the call.
        @param ec Cleared on success, else the first failure.
        @return Bytes consumed by this call, including bytes delivered to a
        rejecting callback.
    */
    std::size_t write_some(bool more, byte_view data, code& ec) {
        if (error_ || done_) {
            ec = error_;
            return 0;
        }
        std::size_t consumed = 0;
        for (;;) {
            event e;
            auto const r = machine_.step(data.subspan(consumed), !more, e);
            consumed += r.consumed;
            switch (r.status) {
                case detail::step_status::event: {
                    code why;
                    if (!deliver(e, why) || why) {
                        error_ = why ? why : make_error_code(errc::handler_error);
                        error_offset_ = e.offset;
                        ec = error_;
                        return consumed;
                    }
                    if (machine_.done()) {
                        done_ = true;
                        ec.clear();
                        return consumed;
                    }
                    break;
                }
                case detail::step_status::need_more: ec.clear(); return consumed;
                case detail::step_status::done:
                    done_ = true;
                    ec.clear();
                    return consumed;
                case detail::step_status::failed:
                    error_ = make_error_code(machine_.error());
                    error_offset_ = machine_.error_offset();
                    ec = error_;
                    return consumed;
            }
        }
    }

    /** Consume characters up to the end of one root document.
        @param more False when this is the last input.
        @param data Input, borrowed only during the call; may be null when size is 0.
        @param size Byte count, embedded zeroes included.
        @param ec Cleared on success, else the first failure.
        @return Bytes consumed by this call.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, code& ec) {
        return write_some(more, (size != 0u) ? as_bytes(std::string_view(data, size)) : byte_view{},
                          ec);
    }
};

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_BASIC_PARSER_HPP
