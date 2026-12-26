// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_WIRE_CURSOR_HPP
#define WEBCPP_DATA_FORMATS_BSON_WIRE_CURSOR_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/cursor.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/events.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/event.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <ranges>

namespace webcpp::data_formats::bson {

namespace detail {

/** Project one complete BSON value without tracking its path a second time. */
class wire_projection {
    byte_view input_;

    [[nodiscard]] byte_view slice(std::size_t from, std::size_t to) const noexcept {
        return input_.subspan(from, to - from);
    }

    [[nodiscard]] std::size_t end_of(byte_view data) const noexcept {
        return static_cast<std::size_t>(data.data() - input_.data()) + data.size();
    }

    static wire::event native_event(element_type t, byte_view encoding) noexcept {
        wire::event w{};
        w.kind = wire::event_kind::native;
        w.subtype = static_cast<std::int64_t>(t);
        w.data = encoding;
        return w;
    }

    [[nodiscard]] static wire::event scalar(event const& n) noexcept {
        wire::event w{};
        switch (n.type) {
            case element_type::float64:
                w.kind = wire::event_kind::floating;
                w.width = 64;
                w.argument = n.value;
                w.number = n.number();
                return w;
            case element_type::int32:
            case element_type::int64:
                // The type byte keeps int32 and int64 apart for a lossless writer.
                w = wire::make_integer(n.int64());
                w.subtype = static_cast<std::int64_t>(n.type);
                return w;
            case element_type::boolean:
                w.kind = wire::event_kind::boolean;
                w.argument = n.value;
                return w;
            case element_type::null: w.kind = wire::event_kind::null; return w;
            case element_type::undefined: w.kind = wire::event_kind::undefined; return w;
            default: return native_event(n.type, n.data);
        }
    }

    /** Copy the header before next() replaces the current native event. */
    template <class Next>
    [[nodiscard]] wire::event compound(event const& header, Next& next,
                                       boost::system::error_code& ec) const {
        auto const n = header;
        if (n.kind != event_kind::code_with_scope_begin) {
            auto const& last = next(ec);
            if (ec) {
                return {};
            }
            auto const end =
                end_of(last.data) + static_cast<std::size_t>(n.type == element_type::regex);
            return native_event(n.type, slice(n.offset, end));
        }
        // Validate the code and the scope, stopping on the matching end.
        for (;;) {
            auto const& last = next(ec);
            if (ec) {
                return {};
            }
            if (last.kind == event_kind::code_with_scope_end && last.depth == n.depth) {
                return native_event(n.type, slice(n.offset, n.offset + n.length));
            }
        }
    }

public:
    /** Borrow the complete input for the duration of the projection. */
    explicit wire_projection(byte_view input) noexcept : input_(input) {}

    /** Map the native current event, consuming the rest of a compound value. */
    template <class Next>
    [[nodiscard]] wire::event current(event const& n, Next& next,
                                      boost::system::error_code& ec) const {
        wire::event w{};
        switch (n.kind) {
            case event_kind::document_begin: w.kind = wire::event_kind::begin_map; break;
            case event_kind::document_end: w.kind = wire::event_kind::end_map; break;
            case event_kind::array_begin: w.kind = wire::event_kind::begin_array; break;
            case event_kind::array_end: w.kind = wire::event_kind::end_array; break;
            case event_kind::key: return wire::make_text(n.text());
            case event_kind::scalar: return scalar(n);
            case event_kind::text:
                if (n.type == element_type::string) {
                    return wire::make_text(n.text());
                }
                return native_event(n.type, slice(n.offset, n.offset + 4 + n.length + 1));
            case event_kind::binary:
                if (n.subtype == binary_subtype::generic) {
                    w = wire::make_bytes(n.data);
                } else {
                    w.kind = wire::event_kind::extension;
                    w.subtype = n.subtype;
                    w.data = n.data;
                    w.count = n.data.size();
                }
                break;
            case event_kind::regex_pattern:
            case event_kind::db_pointer_namespace:
            case event_kind::code_with_scope_begin: return compound(n, next, ec);
            default:
                // A regex_options, db_pointer_id, code_with_scope_end or scope
                // event is consumed with the value it completes.
                ec = make_error_code(errc::invalid_state);
                return {};
        }
        return w;
    }
};

}  // namespace detail

/** A thin adapter presenting a BSON cursor as a wire::event_cursor.

    It owns a native cursor and maps each BSON value to one generic event,
    with full information:

    | BSON | wire::event |
    |---|---|
    | document, array | begin_map / end_map, begin_array / end_array (no count) |
    | element name | text at a key position |
    | string | text |
    | int32, int64 | integer, with the type byte (0x10 or 0x12) in `subtype` |
    | double | floating, width 64, raw bits in `argument` |
    | boolean, null, undefined | boolean, null, undefined |
    | binary subtype 0x00 | bytes |
    | binary of another subtype | extension: subtype in `subtype`, data in `data` (inner payload for 0x02) |
    | every other type | native: type byte in `subtype`, the value's exact encoding in `data` |

    A code with scope becomes one native event; its scope is still
    validated. `offset` is the value's (or key's) first byte. The native
    cursor stays on the last native event of the current value.
*/
class wire_cursor {
    using code = boost::system::error_code;

    bson::cursor native_;
    wire::position_tracker track_;
    wire::event current_{};

    void load(code& ec) {
        if (native_.done()) {
            return;
        }
        auto const next = [&](code& error) {
            native_.next(error);
            return error ? event{} : native_.current();
        };
        auto const offset = native_.current().offset;
        auto w = detail::wire_projection(native_.input()).current(native_.current(), next, ec);
        if (ec) {
            return;
        }
        w.offset = offset;
        track_.annotate(w);
        current_ = w;
    }

public:
    /** Bind stable input and map the first event.
        @param input Encoded bytes kept alive and unchanged by the caller.
        @param ec Cleared, or the failure that ended the cursor.
        @param options Limits and policies.
        @param mode Root framing.
        @param resource Non-null resource for nesting beyond 16 levels.
    */
    wire_cursor(byte_view input, code& ec, parse_options const& options = parse_options(),
                bson::framing mode = framing::single,
                std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : native_(input, ec, options, mode, resource) {
        if (!ec) {
            load(ec);
        }
    }

    /** Refuse a temporary owning range, which would leave the cursor dangling.
        @tparam R An owning contiguous range.
    */
    template <class R>
        requires(std::ranges::contiguous_range<R> && !std::ranges::borrowed_range<R>)
    wire_cursor(R&&, code&, parse_options const& = parse_options(), bson::framing = framing::single,
                std::pmr::memory_resource* = std::pmr::get_default_resource()) = delete;

    /** Whether the cursor is exhausted or failed.
        @return True after normal exhaustion or a failure.
    */
    [[nodiscard]] bool done() const noexcept { return native_.done(); }

    /** Report a native failure even before the first event.
        @return The sticky error, or a clear code.
    */
    [[nodiscard]] code error() const noexcept { return native_.error(); }

    /** The current generic event, valid until next() or skip().
        @return A reference to the event.
    */
    [[nodiscard]] wire::event const& current() const noexcept { return current_; }

    /** Advance by one generic event.
        @param ec Cleared, or the sticky failure.
    */
    void next(code& ec) {
        native_.next(ec);
        if (!ec) {
            load(ec);
        }
    }

    /** Consume the current map or array through its end, or one event.
        @param ec Cleared, or the sticky failure.
    */
    void skip(code& ec) {
        auto const kind = current_.kind;
        if (kind != wire::event_kind::begin_map && kind != wire::event_kind::begin_array) {
            next(ec);
            return;
        }
        native_.skip(ec);
        if (ec) {
            return;
        }
        wire::event closing{};
        closing.kind = kind == wire::event_kind::begin_map ? wire::event_kind::end_map
                                                           : wire::event_kind::end_array;
        track_.annotate(closing);
        load(ec);
    }

    /** The native cursor, positioned on the last native event of the current value.
        @return A reference valid while this cursor lives.
    */
    [[nodiscard]] bson::cursor const& native() const noexcept { return native_; }
};

static_assert(wire::event_cursor<wire_cursor>);

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_WIRE_CURSOR_HPP
