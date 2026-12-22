// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_EVENT_WRITER_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_EVENT_WRITER_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/types.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/error.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::message_pack::adapters {

/** Write generic events into a MessagePack encoder, for wire::forward.

    It declares exactly the operations MessagePack represents: arrays and
    maps with a declared count, null, booleans, integers from -(2^63) to
    2^64-1, floats of width 32 or 64 with their raw bits, definite str and
    bin values including fragments, and extensions with a type from -128 to 127. wire::forward
    therefore refuses, with webcpp.wire unsupported_value and without
    writing, an undefined value, a decimal integer, a tag, a native value
    and fragments without a known string length. The writer refuses, with the same code, a container
    of unknown count, an integer or an extension type outside those ranges
    and a float of another width; the refusal is kept by the encoder.
    The encoder chooses minimal formats and checks the sequence, so
    forwarding the events of a cursor reproduces input that uses minimal
    formats exactly, and any other input as its minimal equivalent.
    Transient event bytes are consumed before the call returns, even
    when a sink can borrow stable payloads for direct encoder calls.
    @tparam Encoder A message_pack::encoder over any sink.
*/
template <class Encoder>
struct event_writer {
    /** The encoder's result type. */
    using result_type = boost::system::result<void>;

    /** The borrowed encoder. */
    Encoder& out;

    /** Borrow a fresh encoder for the lifetime of the event stream.
        @param encoder The destination encoder.
    */
    explicit event_writer(Encoder& encoder) noexcept : out(encoder) {}

    /** Progress of a split str or bin. */
    wire::fragment_state fragments{};

    /** Write a validated part of a definite str or bin.
        @param e Fragment with the total payload length.
        @param first Whether to write the string header.
        @return The encoder's result.
    */
    result_type fragment(wire::event const& e, bool first) {
        if (!e.count) {
            return refuse();
        }
        if (!first) {
            return out.put_payload(e.data, false);
        }
        auto const k = e.kind == wire::event_kind::text ? kind::str : kind::bin;
        return out.put_unsized(k, *e.count, 0, e.data, false, false);
    }

    /** Open an array of a declared count.
        @param count Declared element count; an unknown count is refused.
        @return Success, or the first failure.
    */
    result_type begin_array(std::optional<std::uint64_t> count) {
        if (!count) {
            return refuse();
        }
        return out.begin_array(*count);
    }

    /** Close an array.
        @return Success, or the first failure.
    */
    result_type end_array() { return out.end_array(); }

    /** Open a map of a declared pair count.
        @param count Declared pair count; an unknown count is refused.
        @return Success, or the first failure.
    */
    result_type begin_map(std::optional<std::uint64_t> count) {
        if (!count) {
            return refuse();
        }
        return out.begin_map(*count);
    }

    /** Close a map.
        @return Success, or the first failure.
    */
    result_type end_map() { return out.end_map(); }

    /** Write nil.
        @return Success, or the first failure.
    */
    result_type null() { return out.nil(); }

    /** Write a boolean.
        @param value The boolean.
        @return Success, or the first failure.
    */
    result_type boolean(bool value) { return out.boolean(value); }

    /** Write the integer argument, or -1 - argument when negative.
        @param negative Sign of the value.
        @param argument The value, or -1 - value when negative; at most 2^63 - 1 then.
        @return Success, or the first failure.
    */
    result_type integer(bool negative, std::uint64_t argument) {
        if (!negative) {
            return out.integer(argument);
        }
        if (!std::in_range<std::int64_t>(argument)) {
            return refuse();
        }
        return out.integer(-1 - static_cast<std::int64_t>(argument));
    }

    /** Write a float of width 32 or 64 with its raw bits.
        @param width 32 or 64; another width is refused.
        @param bits The bit pattern in the low width bits.
        @return Success, or the first failure.
    */
    result_type floating(std::uint8_t width, std::uint64_t bits) {
        if (width != 32 && width != 64) {
            return refuse();
        }
        return out.floating(float_bits{.width = width, .bits = bits});
    }

    /** Write a complete str, bytes unchanged.
        @param value The bytes of the str.
        @return Success, or the first failure.
    */
    result_type text(std::string_view value) {
        return out.put_unsized(kind::str, value.size(), 0, wire::as_bytes(value), true, false);
    }

    /** Write a complete bin.
        @param value The octets.
        @return Success, or the first failure.
    */
    result_type bytes(wire::byte_view value) {
        return out.put_unsized(kind::bin, value.size(), 0, value, true, false);
    }

    /** Write an extension, payload unchanged.
        @param type The extension type, from -128 to 127; another one is refused.
        @param payload The data.
        @return Success, or the first failure.
    */
    result_type extension(std::int64_t type, wire::byte_view payload) {
        if (!std::in_range<std::int8_t>(type)) {
            return refuse();
        }
        return out.put_unsized(kind::ext, payload.size(), static_cast<std::int8_t>(type), payload,
                               true, false);
    }

    /** The error code of a failed result.
        @param result A failed result of this writer.
        @return Its code.
    */
    [[nodiscard]] boost::system::error_code error_of(result_type const& result) const {
        return result.error();
    }

private:
    result_type refuse() { return out.fail(wire::make_error_code(wire::errc::unsupported_value)); }
};

/** An lvalue encoder is borrowed.
    @tparam Encoder Encoder type.
*/
template <class Encoder>
event_writer(Encoder&) -> event_writer<Encoder>;

}  // namespace webcpp::data_formats::message_pack::adapters

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_EVENT_WRITER_HPP
