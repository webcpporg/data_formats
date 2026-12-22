// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_ERROR_HPP
#define WEBCPP_DATA_FORMATS_BSON_ERROR_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_category.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/is_error_code_enum.hpp>
#include <boost/system/result.hpp>
#include <boost/system/system_error.hpp>

#include <array>
#include <cstddef>
#include <exception>
#include <string>
#include <type_traits>

namespace webcpp::data_formats::bson {

/** Stable failure identifiers of the webcpp.bson category, zero for success.

    Values are never reused. Every decoding failure carries the absolute byte
    offset named in its description, measured from the first byte given to
    the reader (for a sequence, from the start of the whole input).
*/
enum class errc : int {
    /** No failure. */
    success = 0,
    /** An int32 length field (document, string, binary, code with scope) is negative.

        Offset: the first byte of the length field. */
    negative_length = 1,
    /** A document or array declares fewer than 5 bytes.

        Offset: its length field. */
    document_too_short = 2,
    /** A document or array extends beyond its bound: the parent's terminator, its code-with-scope
       value, or the end of the input.

        Offset: its length field. */
    document_overrun = 3,
    /** The last byte of a document or array is not 0x00.

        Offset: that byte. */
    invalid_terminator = 4,
    /** A 0x00 type byte appears before the last byte of a document.

        Offset: that byte. */
    unexpected_terminator = 5,
    /** A type byte outside 0x01-0x13, 0x7F and 0xFF.

        Offset: that byte. */
    unknown_element_type = 6,
    /** A key, regex pattern or regex options string has no 0x00 before the document's terminator.

        Offset: the first byte of that string. */
    unterminated_cstring = 7,
    /** A value extends into its document's terminator, beyond its parent, or beyond its
       code-with-scope value.

        Offset: the first byte of the value. */
    element_overrun = 8,
    /** A string, code, symbol or namespace declares length 0.

        Offset: its length field. */
    invalid_string_length = 9,
    /** The byte after the declared string content is not 0x00.

        Offset: that byte. */
    unterminated_string = 10,
    /** Text is not well-formed UTF-8.

        Offset: the first byte of the bad sequence (for the encoder, the bad sequence's index in the
       argument). */
    invalid_utf8 = 11,
    /** A boolean byte other than 0x00 and 0x01.

        Offset: that byte. */
    invalid_boolean = 12,
    /** A binary of subtype 0x02 is shorter than 4 bytes or its inner length is not the outer length
       minus 4.

        Offset: the inner length field. */
    invalid_old_binary_length = 13,
    /** A code-with-scope length below 14, or a scope that does not end exactly at that length.

        Offset: the code-with-scope length field. */
    invalid_code_with_scope_length = 14,
    /** Strict array keys: a key other than the next decimal index.

        Offset: the key. */
    invalid_array_key = 15,
    /** Regex options are not in strictly ascending byte order, where required.

        Offset: the first byte of the options. */
    unsorted_regex_options = 16,
    /** Bytes follow a single document.

        Offset: the first such byte. */
    trailing_data = 17,
    /** The input ended inside a root length field (offset: that field), or
        the encoder finished before its root document closed. */
    incomplete_document = 18,
    /** More nested documents, arrays and code-with-scope values than the limit.

        Offset: the value that would exceed it. */
    depth_limit_exceeded = 19,
    /** A root document larger than the configured or the format limit.

        Offset: its length field. */
    document_too_large = 20,
    /** A key, string or binary payload larger than its configured limit.

        Offset: the key, or the value's first byte. */
    size_limit_exceeded = 21,
    /** A document or array, or the whole root, holds more elements than the limit.

        Offset: the type byte of the element that would exceed it. */
    element_limit_exceeded = 22,
    /** The encoder received a value inside a document without a key. */
    missing_key = 23,
    /** The encoder received a key outside a document or after another key. */
    unexpected_key = 24,
    /** The encoder's first operation does not open a document. */
    root_not_document = 25,
    /** A key or regex string given to the encoder contains 0x00. */
    embedded_null = 26,
    /** The operation is not valid in the current state of the object. */
    invalid_state = 27,
    /** A value has a different BSON type than requested. */
    type_mismatch = 28,
    /** A document has no element with the requested key. */
    key_not_found = 29,
    /** The requested array position is outside the array. */
    index_out_of_range = 30,
    /** An integer is outside the range of the requested type. */
    integer_overflow = 31,
    /** The arguments are incompatible with the operation. */
    invalid_argument = 32,
    /** Caller-provided index storage is too small. */
    workspace_exhausted = 33,
    /** A parser handler returned false without setting an error code. */
    handler_error = 34,
    /** A legal value has no lossless representation in the target: an
        unsigned integer above the int64 maximum, a generic event BSON cannot
        express, or a BSON value the destination type cannot hold. */
    unsupported_value = 35,
    /** A closed record lacks a field it describes. */
    missing_field = 36,
    /** A closed record holds a field it does not describe. */
    unknown_field = 37,
    /** A record holds the same field name twice. */
    duplicate_key = 38,
    /** The destination refused a complete element or entry: a unique map or
        index already holds an equivalent key, or a bounded container is full. */
    sink_rejected = 39,
    /** The index could not allocate records or nesting frames. */
    allocation_failure = 40,
    /** A decimal string is malformed or has no exact decimal128 representation. */
    invalid_decimal128_text = 41,
    /** The input is malformed JSON or an invalid Extended JSON wrapper. */
    invalid_extended_json = 42,
};

namespace detail {

/** Boost.System category for stable BSON error identifiers. */
class bson_category final : public boost::system::error_category {
public:
    /** Binds the fixed identity spelled from the ASCII name "bson". */
    constexpr bson_category() noexcept : error_category(0x62736f6e00000000ULL) {}

    /** Reports the fixed category name. */
    char const* name() const noexcept override { return "webcpp.bson"; }

    /** Returns the symbolic identifier of a code, or a fallback. */
    std::string message(int n) const override {
        static constexpr auto names = std::to_array<char const*>({
            "success",
            "negative_length",
            "document_too_short",
            "document_overrun",
            "invalid_terminator",
            "unexpected_terminator",
            "unknown_element_type",
            "unterminated_cstring",
            "element_overrun",
            "invalid_string_length",
            "unterminated_string",
            "invalid_utf8",
            "invalid_boolean",
            "invalid_old_binary_length",
            "invalid_code_with_scope_length",
            "invalid_array_key",
            "unsorted_regex_options",
            "trailing_data",
            "incomplete_document",
            "depth_limit_exceeded",
            "document_too_large",
            "size_limit_exceeded",
            "element_limit_exceeded",
            "missing_key",
            "unexpected_key",
            "root_not_document",
            "embedded_null",
            "invalid_state",
            "type_mismatch",
            "key_not_found",
            "index_out_of_range",
            "integer_overflow",
            "invalid_argument",
            "workspace_exhausted",
            "handler_error",
            "unsupported_value",
            "missing_field",
            "unknown_field",
            "duplicate_key",
            "sink_rejected",
            "allocation_failure",
            "invalid_decimal128_text",
            "invalid_extended_json",
        });
        if (n < 0 || static_cast<std::size_t>(n) >= names.size()) {
            return "unknown_error";
        }
        return names[static_cast<std::size_t>(n)];
    }
};

/** Single immutable category for every BSON condition. */
inline constexpr bson_category category_instance{};

}  // namespace detail

/** The category of every bson::errc value.
    @return A reference with static storage duration.
*/
[[nodiscard]] inline boost::system::error_category const& bson_category() noexcept {
    return detail::category_instance;
}

/** Convert a stable identifier to an error code of the webcpp.bson category.
    @param code BSON condition.
    @return The error code.
*/
[[nodiscard]] inline boost::system::error_code make_error_code(errc code) noexcept {
    return {static_cast<int>(code), detail::category_instance};
}

/** A self-contained failure with its absolute byte offset. */
struct diagnostic {
    /** The failure, usually in the webcpp.bson category. */
    boost::system::error_code code{};
    /** Absolute offset as documented for the code, zero when not applicable. */
    std::size_t offset{};
};

/** Handle access to the value of a failed result.
    @param d Stored diagnostic.
    @param loc Location of the invalid access.
    @note Terminates the program when exceptions are disabled.
*/
[[noreturn]] inline void throw_exception_from_error(diagnostic const& d,
                                                    boost::source_location const& loc) {
#ifdef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
    static_cast<void>(d);
    static_cast<void>(loc);
    std::terminate();
#else
    boost::system::throw_exception_from_error(d.code, loc);
#endif
}

/** A value or a located diagnostic.
    @tparam T Success type.
*/
template <class T>
using result = boost::system::result<T, diagnostic>;

}  // namespace webcpp::data_formats::bson

namespace boost::system {
/** Make bson::errc implicitly convertible to error_code. */
template <>
struct is_error_code_enum<webcpp::data_formats::bson::errc> : std::true_type {};
}  // namespace boost::system

#endif  // WEBCPP_DATA_FORMATS_BSON_ERROR_HPP
