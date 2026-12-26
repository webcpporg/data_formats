// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_ADAPTERS_PARSER_FOR_HPP
#define WEBCPP_DATA_FORMATS_BSON_ADAPTERS_PARSER_FOR_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/adapters/binding.hpp>
#include <webcpp/data_formats/bson/basic_parser.hpp>
#include <webcpp/data_formats/bson/cursor.hpp>
#include <webcpp/data_formats/bson/detail/machine.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/events.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>
#include <webcpp/data_formats/bson/wire_cursor.hpp>

#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/project.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::bson::adapters::detail {

/** A basic_parser handler that turns named callbacks into generic events
    for a wire::typed_reader, so typed input needs no index and no copy of
    the document.

    The events are those of wire_cursor, one per value: documents are maps,
    arrays are sequences, element names are text at key positions, strings
    are text, int32 and int64 are integers with their type byte in
    `subtype`, doubles are 64-bit floats, binary subtype 0x00 is bytes and
    any other subtype an extension. Every other value is one `native` event
    with its type byte: fixed-width values carry their payload, which the
    native leaves read; regex, DBPointer, JavaScript, symbol and code with
    scope carry no data, because no leaf reads them. The code and scope of a
    code with scope are validated by the parser and never delivered. Keys
    and strings keep their fragments, so input may be split anywhere. The
    nesting count, the hidden scope count and the typed reader belong to one
    root: on_reset() clears them, so a parser reset after a success, a
    refusal, a malformation or fail() reads its next root from a clean state.
    @tparam T A document destination.
*/
template <document_destination T, bool Reuse = false>
class into_handler {
    T* out_;
    wire::project_options mapping_;
    std::optional<wire::typed_reader<T, wire_binding, Reuse>> reader_;
    std::array<std::byte, 8> scratch_{};
    std::size_t depth_{};
    std::size_t hidden_{};
    bool done_{};

    bool deliver(wire::event const& e, code& ec) {
        if (!reader_ || done_) {
            ec = make_error_code(errc::invalid_state);
            return false;
        }
        auto const flow = (*reader_)(e, ec);
        if (ec) {
            return false;
        }
        if (flow == wire::flow::stop) {
            done_ = true;
        }
        return true;
    }

    static wire::event of_kind(wire::event_kind kind, bool partial = false) noexcept {
        wire::event e{};
        e.kind = kind;
        e.partial = partial;
        return e;
    }

    bool fragment(wire::event_kind kind, std::string_view s, bool partial, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        auto e = of_kind(kind, partial);
        e.data = wire::as_bytes(s);
        return deliver(e, ec);
    }

    bool native(element_type t, byte_view data, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        auto e = of_kind(wire::event_kind::native);
        e.subtype = static_cast<std::int64_t>(t);
        e.data = data;
        return deliver(e, ec);
    }

    bool native64(element_type t, std::uint64_t v, code& ec) {
        bson::detail::store_le(scratch_.data(), v);
        return native(t, scratch_, ec);
    }

    bool integer(std::int64_t v, element_type t, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        auto e = wire::make_integer(v);
        e.subtype = static_cast<std::int64_t>(t);
        return deliver(e, ec);
    }

    bool open(wire::event_kind kind, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        if (depth_++ == 0) {
            if (out_ == nullptr) {
                ec = make_error_code(errc::invalid_argument);
                return false;
            }
            reader_.emplace(*out_, mapping_);
            done_ = false;
        }
        return deliver(of_kind(kind), ec);
    }

    bool close(wire::event_kind kind, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        --depth_;
        return deliver(of_kind(kind), ec);
    }

    bool binary(byte_view b, std::uint8_t subtype, bool partial, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        auto e = of_kind(subtype == binary_subtype::generic ? wire::event_kind::bytes
                                                            : wire::event_kind::extension,
                         partial);
        e.subtype = subtype;
        e.data = b;
        return deliver(e, ec);
    }

public:
    /** Borrow the destination across parser resets.
        @param out Destination, alive while the parser runs.
        @param mapping Policy for unknown record keys.
    */
    explicit into_handler(T* out, wire::project_options mapping = {}) noexcept
        : out_(out), mapping_(mapping) {}

    /** Whether the root value is complete and stored.
        @return True after the root document's end, until the parser resets.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** Forget the previous root, called by basic_parser::reset().

        The destination keeps what the previous root stored; the next root
        assigns a record when it completes and clears a map when it starts.
    */
    void on_reset() noexcept {
        reader_.reset();
        depth_ = 0;
        hidden_ = 0;
        done_ = false;
    }

    /** Open the root, a document value or a scope. */
    bool on_document_begin(std::size_t /*unused*/, code& ec) {
        return open(wire::event_kind::begin_map, ec);
    }

    /** Close a document. */
    bool on_document_end(std::size_t /*unused*/, code& ec) {
        return close(wire::event_kind::end_map, ec);
    }

    /** Open an array. */
    bool on_array_begin(std::size_t /*unused*/, code& ec) {
        return open(wire::event_kind::begin_array, ec);
    }

    /** Close an array. */
    bool on_array_end(std::size_t /*unused*/, code& ec) {
        return close(wire::event_kind::end_array, ec);
    }

    /** A key fragment. */
    bool on_key_part(std::string_view s, code& ec) {
        return fragment(wire::event_kind::text, s, true, ec);
    }

    /** The last key fragment. */
    bool on_key(std::string_view s, code& ec) {
        return fragment(wire::event_kind::text, s, false, ec);
    }

    /** A double. */
    bool on_double(double v, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        auto e = of_kind(wire::event_kind::floating);
        e.width = 64;
        e.argument = std::bit_cast<std::uint64_t>(v);
        e.number = v;
        return deliver(e, ec);
    }

    /** An int32. */
    bool on_int32(std::int32_t v, code& ec) { return integer(v, element_type::int32, ec); }

    /** An int64. */
    bool on_int64(std::int64_t v, code& ec) { return integer(v, element_type::int64, ec); }

    /** A boolean. */
    bool on_bool(bool v, code& ec) {
        if (hidden_ != 0u) {
            return true;
        }
        auto e = of_kind(wire::event_kind::boolean);
        e.argument = v ? 1 : 0;
        return deliver(e, ec);
    }

    /** Null. */
    bool on_null(code& ec) { return hidden_ || deliver(of_kind(wire::event_kind::null), ec); }

    /** Undefined. */
    bool on_undefined(code& ec) {
        return hidden_ || deliver(of_kind(wire::event_kind::undefined), ec);
    }

    /** Min key. */
    bool on_min_key(code& ec) { return native(element_type::min_key, {}, ec); }

    /** Max key. */
    bool on_max_key(code& ec) { return native(element_type::max_key, {}, ec); }

    /** A UTC datetime. */
    bool on_datetime(std::int64_t v, code& ec) {
        return native64(element_type::datetime, static_cast<std::uint64_t>(v), ec);
    }

    /** A timestamp. */
    bool on_timestamp(bson::timestamp t, code& ec) {
        return native64(element_type::timestamp,
                        (static_cast<std::uint64_t>(t.seconds) << 32U) | t.increment, ec);
    }

    /** An ObjectId. */
    bool on_object_id(bson::object_id const& id, code& ec) {
        return native(element_type::object_id, id.bytes, ec);
    }

    /** A decimal128. */
    bool on_decimal128(bson::decimal128 const& d, code& ec) {
        return native(element_type::decimal128, d.bytes, ec);
    }

    /** A string fragment. */
    bool on_string_part(std::string_view s, code& ec) {
        return fragment(wire::event_kind::text, s, true, ec);
    }

    /** The last string fragment. */
    bool on_string(std::string_view s, code& ec) {
        return fragment(wire::event_kind::text, s, false, ec);
    }

    /** A JavaScript fragment: delivered with the last one. */
    bool on_javascript_part(std::string_view /*unused*/, code& /*unused*/) { return true; }

    /** JavaScript code, or the code of a code with scope. */
    bool on_javascript(std::string_view /*unused*/, code& ec) {
        return native(element_type::javascript, {}, ec);
    }

    /** A symbol fragment: delivered with the last one. */
    bool on_symbol_part(std::string_view /*unused*/, code& /*unused*/) { return true; }

    /** A symbol. */
    bool on_symbol(std::string_view /*unused*/, code& ec) {
        return native(element_type::symbol, {}, ec);
    }

    /** A binary fragment. */
    bool on_binary_part(byte_view b, std::uint8_t subtype, code& ec) {
        return binary(b, subtype, true, ec);
    }

    /** The last binary fragment. */
    bool on_binary(byte_view b, std::uint8_t subtype, code& ec) {
        return binary(b, subtype, false, ec);
    }

    /** A regex pattern fragment: delivered with the options. */
    bool on_regex_pattern_part(std::string_view /*unused*/, code& /*unused*/) { return true; }

    /** The last regex pattern fragment. */
    bool on_regex_pattern(std::string_view /*unused*/, code& /*unused*/) { return true; }

    /** A regex options fragment. */
    bool on_regex_options_part(std::string_view /*unused*/, code& /*unused*/) { return true; }

    /** The regex options complete the value. */
    bool on_regex_options(std::string_view /*unused*/, code& ec) {
        return native(element_type::regex, {}, ec);
    }

    /** A DBPointer namespace fragment: delivered with the ObjectId. */
    bool on_db_pointer_namespace_part(std::string_view /*unused*/, code& /*unused*/) {
        return true;
    }

    /** The last DBPointer namespace fragment. */
    bool on_db_pointer_namespace(std::string_view /*unused*/, code& /*unused*/) { return true; }

    /** The ObjectId completes the DBPointer. */
    bool on_db_pointer_id(bson::object_id const& /*unused*/, code& ec) {
        return native(element_type::db_pointer, {}, ec);
    }

    /** A code with scope opens: its code and scope are not delivered. */
    bool on_code_with_scope_begin(std::size_t /*unused*/, code& /*unused*/) {
        ++hidden_;
        return true;
    }

    /** A code with scope closes and becomes one native event. */
    bool on_code_with_scope_end(code& ec) {
        --hidden_;
        return native(element_type::javascript_with_scope, {}, ec);
    }
};

/** Check one complete document with the cursor, without delivering anything.
    @param input Bytes of one document.
    @param options Limits and reading policies.
    @return The reader's first failure, trailing data included, or a clear code.
*/
inline code validate_document(byte_view input, parse_options const& options) {
    code ec;
    cursor in(input, ec, options);
    while (!ec && !in.done()) {
        in.next(ec);
    }
    return ec;
}

}  // namespace webcpp::data_formats::bson::adapters::detail

namespace webcpp::data_formats::bson {

/** A push parser that fills an application value as fragments arrive.

    Construct it with the parse options and a pointer to the destination,
    then feed it with write_some(); it stops at the end of the root document.
    Each root starts a fresh typed reader: a record root is assigned when its
    document closes, a map root is cleared at its start and receives each
    complete entry. The handler's done() reports a stored root. After a
    success, a refusal, a malformation or fail(), reset() makes the parser
    ready for the next root with the same destination.
    @tparam T A described record or a dynamic map.
*/
template <adapters::document_destination T>
using parser_for = basic_parser<adapters::detail::into_handler<T>>;

namespace adapters::detail {

/** Read exactly one root into the destination supplied by Codecs. */
template <adapters::document_destination T>
void read_complete(T& out, byte_view input, boost::system::error_code& ec,
                   parse_options const& options = parse_options(),
                   wire::project_options mapping = {}) {
    using bson::detail::step_status;
    bson::detail::machine decoder(options, std::pmr::get_default_resource());
    // The recognizer replaces this event on each step. Its payload borrows
    // the input, which stays valid throughout the conversion.
    event current;
    auto const native = [&](code& error) -> event const& {
        auto const step = decoder.step(input.subspan(decoder.position()), true, current);
        if (step.status != step_status::event) {
            error = make_error_code(step.status == step_status::failed ? decoder.error()
                                                                       : errc::incomplete_document);
        }
        return current;
    };
    auto const next = [&](bool /*unused*/, code& error) -> wire::event {
        auto const& n = native(error);
        if (error) {
            return {};
        }
        return bson::detail::wire_projection(input).current(n, native, error);
    };
    wire::read_value<wire_binding>(out, next, ec, mapping);
    if (ec) {
        // A destination can refuse a value before a later malformation is
        // reached: malformed input is reported as such, whatever the destination.
        if (auto const malformed = adapters::detail::validate_document(input, options)) {
            ec = malformed;
        }
        return;
    }
    if (decoder.position() != input.size()) {
        ec = make_error_code(errc::trailing_data);
    } else if (!decoder.done()) {
        ec = make_error_code(errc::incomplete_document);
    }
}

}  // namespace adapters::detail

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_ADAPTERS_PARSER_FOR_HPP
