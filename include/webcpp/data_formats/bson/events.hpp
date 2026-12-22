// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_BSON_EVENTS_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/types.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace webcpp::data_formats::bson {

/** The native events of the BSON recognizer.

    Every reader (the push parser, the cursor and the view index) produces
    these events from the same state machine. Documents, arrays and
    code-with-scope values open and close explicitly; an element of a
    document is a `key` event followed by its value; an element of an array
    is its value alone (array keys are checked, never delivered). Field order
    and repeated names are preserved exactly as encoded.
*/
enum class event_kind : std::uint8_t {
    /** Opens the root, an embedded document or a code-with-scope scope.

        `type` is `document`, or `javascript_with_scope` for a scope. */
    document_begin,
    /** Closes the innermost document. */
    document_end,
    /** Opens an array. */
    array_begin,
    /** Closes the innermost array. */
    array_end,
    /** A fragment of an element name; `type` is the element's type. */
    key,
    /** A complete fixed-width or valueless value: float64, undefined,
        object_id, boolean, datetime, null, int32, timestamp, int64,
        decimal128, min_key or max_key. */
    scalar,
    /** A fragment of the content of a string, javascript or symbol value, or
        of the code of a code-with-scope value (`type` javascript_with_scope). */
    text,
    /** A fragment of binary data, with its subtype. */
    binary,
    /** A fragment of a regex pattern. */
    regex_pattern,
    /** A fragment of regex options; the final fragment completes the value. */
    regex_options,
    /** A fragment of a DBPointer namespace. */
    db_pointer_namespace,
    /** The 12-byte ObjectId of a DBPointer; completes the value. */
    db_pointer_id,
    /** Opens a code-with-scope value; its code and scope document follow. */
    code_with_scope_begin,
    /** Closes a code-with-scope value after its scope document. */
    code_with_scope_end,
};

/** One native event, valid until the producing reader advances.

    | Field | Meaning |
    |---|---|
    | `element` | Offset of the element's type byte; for a root or a scope, of the value. |
    | `offset` | Offset of the value's first byte; for a key, of the key's first byte. |
    | `length` | Begin and end events: the declared byte length. `text`, `binary`, `db_pointer_namespace`: the total content length (for binary subtype 0x02, the inner payload). Keys and regex strings: the total length, on the final fragment only. `scalar`: the payload size. |
    | `delivered` | Content bytes delivered by earlier fragments of the same string. |
    | `data` | Key, content or payload bytes: the fragment for partial kinds, the whole payload for `scalar` and `db_pointer_id`. |
    | `value` | `scalar`: the integer reading of the payload (int32 sign-extended, int64, datetime, raw float64 bits, timestamp with seconds in the high half, boolean 0 or 1). End events: the element count. |

    Offsets are absolute: they count every byte given to the reader since it
    was created or reset. Payload bytes are borrowed from the input when they
    arrived in one piece, otherwise from the reader's own scratch; both
    expire when the reader advances.
*/
struct event {
    /** What the event denotes. */
    event_kind kind{};
    /** The BSON type of the value or element. */
    // Zero, no type until an event sets it: BSON spends the byte 0x00 on a document's end.
    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization)
    element_type type{};
    /** Binary subtype of a `binary` event. */
    std::uint8_t subtype{};
    /** Further fragments of the same key or string follow. */
    bool partial{};
    /** Open documents, arrays and code-with-scope values around the event. */
    std::uint32_t depth{};
    /** See the table above. */
    std::size_t element{};
    /** See the table above. */
    std::size_t offset{};
    /** See the table above. */
    std::size_t length{};
    /** See the table above. */
    std::size_t delivered{};
    /** See the table above. */
    byte_view data{};
    /** See the table above. */
    std::uint64_t value{};

    /** The data as characters.
        @return A view of `data`.
    */
    [[nodiscard]] std::string_view text() const noexcept { return as_text(data); }

    /** The int32 of an int32 scalar.
        @return The value.
    */
    [[nodiscard]] std::int32_t int32() const noexcept { return static_cast<std::int32_t>(value); }

    /** The int64 of an int64 or datetime scalar.
        @return The value.
    */
    [[nodiscard]] std::int64_t int64() const noexcept { return static_cast<std::int64_t>(value); }

    /** The double of a float64 scalar, bits preserved.
        @return The value.
    */
    [[nodiscard]] double number() const noexcept { return std::bit_cast<double>(value); }

    /** The boolean of a boolean scalar.
        @return The value.
    */
    [[nodiscard]] bool boolean() const noexcept { return value != 0; }

    /** The timestamp of a timestamp scalar.
        @return Increment and seconds.
    */
    [[nodiscard]] bson::timestamp timestamp() const noexcept {
        return {
            .increment = static_cast<std::uint32_t>(value),
            .seconds = static_cast<std::uint32_t>(value >> 32U),
        };
    }

    /** The ObjectId of an object_id scalar or a db_pointer_id event.
        @return A copy of the 12 bytes.
    */
    [[nodiscard]] bson::object_id object_id() const noexcept {
        bson::object_id id;
        if (data.size() == id.bytes.size()) {
            std::memcpy(id.bytes.data(), data.data(), id.bytes.size());
        }
        return id;
    }

    /** The decimal128 of a decimal128 scalar.
        @return A copy of the 16 bytes.
    */
    [[nodiscard]] bson::decimal128 decimal128() const noexcept {
        bson::decimal128 d;
        if (data.size() == d.bytes.size()) {
            std::memcpy(d.bytes.data(), data.data(), d.bytes.size());
        }
        return d;
    }
};

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_EVENTS_HPP
