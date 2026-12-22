// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_ADAPTERS_EVENT_WRITER_HPP
#define WEBCPP_DATA_FORMATS_BSON_ADAPTERS_EVENT_WRITER_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/cursor.hpp>
#include <webcpp/data_formats/bson/encoder.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/events.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::bson::adapters {

namespace detail {

/** The content of a BSON string encoding (int32 n, n - 1 bytes, 0x00) filling all of b. */
inline std::optional<std::string_view> string_encoding(byte_view b) noexcept {
    if (b.size() < 5) {
        return std::nullopt;
    }
    auto const n = bson::detail::load_i32(b.data());
    if (n < 1 || static_cast<std::size_t>(n) != b.size() - 4 || b.back() != std::byte{0}) {
        return std::nullopt;
    }
    return as_text(b.subspan(4, b.size() - 5));
}

/** Write the native events of a cursor, from its current event to its end, into an encoder.

    Values are written exactly as read: regex options in their encoded order
    (the encoder refuses unsorted ones rather than repairing them), binary
    subtype 0x02 through its inner payload, deprecated types as themselves.
    @param in Primed cursor.
    @param out Encoder positioned where the first event belongs.
    @return Success, or the cursor's or the encoder's first failure.
*/
template <class Sink>
boost::system::result<void> replay(cursor& in, encoder<Sink>& out) {
    // The complete scope buffer outlives every borrowed field in this replay.
    std::string_view pattern;
    std::string_view collection;
    boost::system::error_code ec;
    while (!in.done()) {
        auto const& e = in.current();
        boost::system::result<void> r;
        switch (e.kind) {
            case event_kind::document_begin: r = out.begin_document(); break;
            case event_kind::document_end: r = out.end_document(); break;
            case event_kind::array_begin: r = out.begin_array(); break;
            case event_kind::array_end: r = out.end_array(); break;
            case event_kind::key: r = out.key(e.text()); break;
            case event_kind::scalar:
                switch (e.type) {
                    case element_type::float64: r = out.float64(e.number()); break;
                    case element_type::int32: r = out.int32(e.int32()); break;
                    case element_type::int64: r = out.int64(e.int64()); break;
                    case element_type::datetime: r = out.datetime(e.int64()); break;
                    case element_type::timestamp: r = out.timestamp(e.timestamp()); break;
                    case element_type::boolean: r = out.boolean(e.boolean()); break;
                    case element_type::null: r = out.null(); break;
                    case element_type::undefined: r = out.undefined(); break;
                    case element_type::min_key: r = out.min_key(); break;
                    case element_type::max_key: r = out.max_key(); break;
                    case element_type::object_id: r = out.object_id(e.object_id()); break;
                    default: r = out.decimal128(e.decimal128()); break;
                }
                break;
            case event_kind::text:
                switch (e.type) {
                    case element_type::string: r = out.string(e.text()); break;
                    case element_type::javascript: r = out.javascript(e.text()); break;
                    case element_type::symbol: r = out.symbol(e.text()); break;
                    default: r = out.begin_code_with_scope(e.text()); break;
                }
                break;
            case event_kind::binary: r = out.binary(e.data, e.subtype); break;
            case event_kind::regex_pattern: pattern = e.text(); break;
            case event_kind::regex_options: r = out.regex(pattern, e.text()); break;
            case event_kind::db_pointer_namespace: collection = e.text(); break;
            case event_kind::db_pointer_id: r = out.db_pointer(collection, e.object_id()); break;
            case event_kind::code_with_scope_begin: break;
            case event_kind::code_with_scope_end: r = out.end_code_with_scope(); break;
        }
        if (!r) {
            return r;
        }
        in.next(ec);
        if (ec) {
            return ec;
        }
    }
    if (auto const failure = in.error()) {
        return failure;
    }
    return {};
}

}  // namespace detail

/** Write generic events into the push encoder, for wire::forward and adapters::forward.

    It declares exactly the operations BSON represents: maps and arrays
    (documents and arrays, any declared count), null, undefined, booleans,
    integers in the int64 range, 64-bit floats with their raw bits, complete
    text (an element name where the encoder expects a key, otherwise a
    string), complete bytes (binary subtype 0x00), extensions with a type
    code from 1 to 255 (binary of that subtype, the inner payload for 0x02)
    and native events whose type code is a BSON type byte and whose data is
    that value's exact encoding, as wire_cursor produces them. Anything else
    is refused with unsupported_value and nothing is written: a fragment, a
    tag, a decimal integer beyond 64 bits, an integer outside int64, a float
    of another width, an extension outside 1..255, a native event of another
    type code or with a malformed encoding. Native events carry no format
    identity, so a foreign native event whose code is also a BSON type byte
    is accepted only when its data is a valid encoding of that type.

    Its integer(negative, argument, subtype) receives the `subtype` of each
    integer event, which wire::forward passes to a writer that declares it:
    an integer goes to int32 when the subtype is 0x10 (refused when it does
    not fit) and to int64 when it is 0x12, the type bytes wire_cursor puts
    there, so forwarding BSON to BSON through wire::forward, adapters::forward
    or either encoder_visitor keeps int32 and int64 apart and reproduces
    canonical input exactly. With any other subtype, as from another format,
    an integer takes the smallest of int32 and int64 that holds it. The
    encoder checks the sequence: a misplaced event is refused with the
    encoder's own error.
    @tparam Sink A seekable sink.
*/
template <class Sink>
struct event_writer {
    /** The result of every operation. */
    using result_type = boost::system::result<void>;

    /** The borrowed encoder. */
    encoder<Sink>& out;

    /** Open an array; a declared count is not needed.
        @return Success or the encoder's failure.
    */
    result_type begin_array(std::optional<std::uint64_t> /*unused*/) { return out.begin_array(); }

    /** Close an array.
        @return Success or the encoder's failure.
    */
    result_type end_array() { return out.end_array(); }

    /** Open a document; a declared count is not needed.
        @return Success or the encoder's failure.
    */
    result_type begin_map(std::optional<std::uint64_t> /*unused*/) { return out.begin_document(); }

    /** Close a document.
        @return Success or the encoder's failure.
    */
    result_type end_map() { return out.end_document(); }

    /** Write null.
        @return Success or the encoder's failure.
    */
    result_type null() { return out.null(); }

    /** Write undefined.
        @return Success or the encoder's failure.
    */
    result_type undefined() { return out.undefined(); }

    /** Write a boolean.
        @param value The boolean.
        @return Success or the encoder's failure.
    */
    result_type boolean(bool value) { return out.boolean(value); }

    /** Write an integer without a BSON type byte: int32 when it fits, else int64.

        wire::forward calls the three-argument overload; this one serves
        direct callers that have no type byte.
        @param negative The value is -1 - argument when true.
        @param argument Magnitude as in wire::event.
        @return Success, unsupported_value outside int64, or the encoder's failure.
    */
    result_type integer(bool negative, std::uint64_t argument) {
        return integer(negative, argument, 0);
    }

    /** Write an integer with the subtype of its event, which wire::forward passes.
        @param negative The value is -1 - argument when true.
        @param argument Magnitude as in wire::event.
        @param subtype The event's `subtype`: 0x10 for int32 (unsupported_value
        when the value does not fit), 0x12 for int64, anything else for the
        smallest of int32 and int64 that holds the value.
        @return Success, unsupported_value, or the encoder's failure.
    */
    result_type integer(bool negative, std::uint64_t argument, std::int64_t subtype) {
        // The parentheses keep a windows.h max macro from expanding.
        constexpr auto max64 =
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
        if (argument > max64) {
            return refuse();
        }
        auto const v = negative ? -static_cast<std::int64_t>(argument) - 1
                                : static_cast<std::int64_t>(argument);
        bool const fits32 = std::in_range<std::int32_t>(v);
        if (subtype == static_cast<std::int64_t>(element_type::int64)) {
            return out.int64(v);
        }
        if (subtype == static_cast<std::int64_t>(element_type::int32) && !fits32) {
            return refuse();
        }
        return fits32 ? out.int32(static_cast<std::int32_t>(v)) : out.int64(v);
    }

    /** Write a 64-bit float with its raw bits; other widths are refused.
        @param width IEEE width in bits.
        @param bits Raw bits.
        @return Success, unsupported_value, or the encoder's failure.
    */
    result_type floating(std::uint8_t width, std::uint64_t bits) {
        if (width != 64) {
            return refuse();
        }
        return out.float64(std::bit_cast<double>(bits));
    }

    /** Write an element name where a key is expected, otherwise a string.
        @param value Complete UTF-8 text.
        @return Success or the encoder's failure.
    */
    result_type text(std::string_view value) {
        return out.expects_key() ? out.key(value) : out.string(value);
    }

    /** Write generic binary data, subtype 0x00.
        @param value Complete data.
        @return Success or the encoder's failure.
    */
    result_type bytes(wire::byte_view value) { return out.binary(value); }

    /** Write binary data of a subtype from 1 to 255.
        @param subtype The extension's type code.
        @param data Complete data; for subtype 0x02 the inner payload.
        @return Success, unsupported_value, or the encoder's failure.
    */
    result_type extension(std::int64_t subtype, wire::byte_view data) {
        if (subtype < 1 || subtype > 255) {
            return refuse();
        }
        return out.binary(data, static_cast<std::uint8_t>(subtype));
    }

    /** Write a BSON value from its exact encoding.
        @param type A BSON type byte.
        @param encoding The value's bytes, without type byte and key.
        @return Success, unsupported_value, or the encoder's failure.
    */
    result_type native(std::int64_t type, wire::byte_view encoding) {
        if (type < 0 || type > 0xff) {
            return refuse();
        }
        auto const t = static_cast<element_type>(type);
        if (auto const width = fixed_size(t); width >= 0) {
            return std::cmp_equal(encoding.size(), width) ? fixed_value(t, encoding.data())
                                                          : refuse();
        }
        switch (t) {
            case element_type::string:
            case element_type::javascript:
            case element_type::symbol: return text_value(t, encoding);
            case element_type::regex: return regex_value(encoding);
            case element_type::db_pointer: return db_pointer_value(encoding);
            case element_type::javascript_with_scope: return code_with_scope(encoding);
            default: return refuse();
        }
    }

    /** The error code of a failed result.
        @param result A failed result.
        @return Its code.
    */
    [[nodiscard]] boost::system::error_code error_of(result_type const& result) const {
        return result.error();
    }

private:
    static result_type refuse() { return make_error_code(errc::unsupported_value); }

    /** A fixed-width value from an encoding of its type's width. */
    result_type fixed_value(element_type t, std::byte const* p) {
        switch (t) {
            case element_type::float64:
                return out.float64(std::bit_cast<double>(bson::detail::load_le<std::uint64_t>(p)));
            case element_type::undefined: return out.undefined();
            case element_type::object_id: {
                bson::object_id id;
                std::memcpy(id.bytes.data(), p, 12);
                return out.object_id(id);
            }
            case element_type::boolean:
                return static_cast<std::uint8_t>(p[0]) > 1 ? refuse()
                                                           : out.boolean(p[0] != std::byte{0});
            case element_type::datetime:
                return out.datetime(
                    static_cast<std::int64_t>(bson::detail::load_le<std::uint64_t>(p)));
            case element_type::null: return out.null();
            case element_type::int32: return out.int32(bson::detail::load_i32(p));
            case element_type::timestamp: {
                auto const v = bson::detail::load_le<std::uint64_t>(p);
                return out.timestamp({
                    .increment = static_cast<std::uint32_t>(v),
                    .seconds = static_cast<std::uint32_t>(v >> 32U),
                });
            }
            case element_type::int64:
                return out.int64(
                    static_cast<std::int64_t>(bson::detail::load_le<std::uint64_t>(p)));
            case element_type::decimal128: {
                bson::decimal128 d;
                std::memcpy(d.bytes.data(), p, 16);
                return out.decimal128(d);
            }
            case element_type::max_key: return out.max_key();
            case element_type::min_key: return out.min_key();
            default: return refuse();
        }
    }

    /** A string, JavaScript code or a symbol: one string encoding filling all of it. */
    result_type text_value(element_type t, wire::byte_view encoding) {
        auto const s = detail::string_encoding(encoding);
        if (!s) {
            return refuse();
        }
        switch (t) {
            case element_type::string: return out.string(*s);
            case element_type::javascript: return out.javascript(*s);
            default: return out.symbol(*s);
        }
    }

    /** A regex: two cstrings filling the encoding exactly. */
    result_type regex_value(wire::byte_view encoding) {
        auto const text = as_text(encoding);
        auto const first = text.find('\0');
        if (first == std::string_view::npos || first + 1 >= text.size() || text.back() != '\0') {
            return refuse();
        }
        auto const options = text.substr(first + 1, text.size() - first - 2);
        if (options.contains('\0')) {
            return refuse();
        }
        return out.regex(text.substr(0, first), options);
    }

    /** A DBPointer: a string encoding, then an ObjectId. */
    result_type db_pointer_value(wire::byte_view encoding) {
        auto const size = encoding.size();
        if (size < 17) {
            return refuse();
        }
        auto const s = detail::string_encoding(encoding.first(size - 12));
        if (!s) {
            return refuse();
        }
        bson::object_id id;
        std::memcpy(id.bytes.data(), encoding.data() + size - 12, 12);
        return out.db_pointer(*s, id);
    }

    /** A code with scope: int32 total, the code string, the scope document. */
    result_type code_with_scope(wire::byte_view encoding) {
        auto const size = encoding.size();
        if (size < 14 || std::cmp_not_equal(bson::detail::load_i32(encoding.data()), size)) {
            return refuse();
        }
        auto const n = bson::detail::load_i32(encoding.data() + 4);
        if (n < 1 || static_cast<std::size_t>(n) > size - 8 - 5) {
            return refuse();
        }
        auto const code =
            detail::string_encoding(encoding.subspan(4, 4 + static_cast<std::size_t>(n)));
        if (!code) {
            return refuse();
        }
        auto const scope = encoding.subspan(8 + static_cast<std::size_t>(n));
        boost::system::error_code ec;
        // Priming only checks the root header. Validate through the final
        // terminator and framing check before patching the pending key.
        {
            cursor check(scope, ec);
            check.skip(ec);
            if (ec) {
                return refuse();
            }
        }
        cursor in(scope, ec);
        if (ec) {
            return refuse();
        }
        if (auto r = out.begin_code_with_scope(*code); !r) {
            return r;
        }
        // A malformed scope is refused; an encoder failure keeps its own code.
        if (auto const r = detail::replay(in, out); !r) {
            return in.error() ? refuse() : r;
        }
        return out.end_code_with_scope();
    }
};

/** Forward one generic event to a BSON event writer, reporting refusals in BSON's category.

    It is wire::forward, which passes an integer's `subtype` to the writer's
    three-argument integer() and so keeps int32 and int64 apart, except that
    an event the writer lacks or a fragment, which wire::forward reports as
    wire::errc::unsupported_value, is reported as
    bson::errc::unsupported_value, the code the writer's own refusals carry.
    @tparam W An event writer.
    @param e Event to forward.
    @param w Event writer.
    @param ec Set on refusal or encoder failure.
    @return wire::flow::next.
*/
template <class W>
wire::flow forward(wire::event const& e, W& w, boost::system::error_code& ec) {
    auto const flow = wire::forward(e, w, ec);
    if (ec == wire::errc::unsupported_value) {
        ec = make_error_code(errc::unsupported_value);
    }
    return flow;
}

/** Present an event writer as a visitor that forwards through adapters::forward.

    Use it with wire::drive to copy a cursor into an encoder; refusals carry
    bson::errc::unsupported_value. wire::encoder_visitor copies alike and
    reports wire::errc::unsupported_value for an event the writer lacks.
    @tparam W An event writer.
*/
template <class W>
struct encoder_visitor {
    /** The borrowed event writer. */
    W& writer;

    /** Forward one event.
        @param e Event.
        @param ec Set on refusal or encoder failure.
        @return wire::flow::next.
    */
    wire::flow operator()(wire::event const& e, boost::system::error_code& ec) {
        return adapters::forward(e, writer, ec);
    }
};

}  // namespace webcpp::data_formats::bson::adapters

#endif  // WEBCPP_DATA_FORMATS_BSON_ADAPTERS_EVENT_WRITER_HPP
