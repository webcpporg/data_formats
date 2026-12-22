// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_ERROR_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_ERROR_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_category.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/is_error_code_enum.hpp>
#include <boost/system/result.hpp>
#include <boost/system/system_error.hpp>

#include <array>
#include <cstddef>
#include <exception>
#include <iterator>
#include <string>
#include <type_traits>

namespace webcpp::data_formats::message_pack {

/** Stable failure identifiers of the MessagePack library.

    The values are fixed and never reused; zero is success. Input errors
    name the first malformed or unsupported token; budget errors name the
    limit that stopped the operation.
*/
enum class errc : int {
    /** The operation succeeded. */
    success = 0,
    /** The input ended before the current value was complete. */
    incomplete = 1,
    /** The never-used marker 0xc1 appeared where a value was expected. */
    reserved_marker = 2,
    /** An extension of type -1 is not a valid 32, 64 or 96-bit timestamp. */
    invalid_timestamp = 3,
    /** Bytes follow the single root the operation requires. */
    trailing_data = 4,
    /** Containers are nested deeper than the configured depth. */
    depth_limit_exceeded = 5,
    /** The document is longer than the configured input budget. */
    input_limit_exceeded = 6,
    /** A str, bin or ext payload is longer than the configured budget. */
    payload_limit_exceeded = 7,
    /** The document holds more values than the configured budget. */
    item_limit_exceeded = 8,
    /** An array or a map declares more members than the configured budget. */
    element_limit_exceeded = 9,
    /** Text is not well-formed UTF-8 where valid text is required. */
    invalid_utf8 = 10,
    /** The value has a different kind than the operation requires. */
    type_mismatch = 11,
    /** The integer is outside the range of the requested type. */
    integer_overflow = 12,
    /** The map has no such key. */
    key_not_found = 13,
    /** The requested position is outside the array. */
    index_out_of_range = 14,
    /** The operation is not valid in the current state of the object. */
    invalid_state = 15,
    /** The arguments are not valid for the operation. */
    invalid_argument = 16,
    /** An event receiver refused an event. */
    handler_error = 17,
    /** The output storage cannot hold the next token. */
    insufficient_buffer = 18,
    /** The output would exceed the configured budget. */
    output_limit_exceeded = 19,
    /** A container or a payload received a different number of members or bytes than it declared.
     */
    count_mismatch = 20,
    /** A length or a count does not fit the 32 bits MessagePack allows. */
    length_overflow = 21,
    /** The requested wire format cannot hold the value or is not allowed. */
    invalid_width = 22,
    /** Caller-provided storage is exhausted. */
    workspace_exhausted = 23,
    /** Storage allocation failed. */
    allocation_failure = 24,
    /** A legal value has no lossless representation in the target. */
    unsupported_value = 25,
    /** A closed record lacks a required field. */
    missing_field = 26,
    /** A closed record contains a field it does not describe. */
    unknown_field = 27,
    /** A map contains the same key twice where keys must be unique. */
    duplicate_key = 28,
    /** A destination container refused a complete element or entry. */
    sink_rejected = 29,
    /** Map keys violate the order of the deterministic profile. */
    unordered_keys = 30,
    /** The source shape cannot be expressed in MessagePack. */
    unsupported_shape = 31,
};

namespace detail {

/** Boost.System category for the stable MessagePack identifiers. */
class message_pack_category final : public boost::system::error_category {
public:
    /** Binds the fixed identity spelled from the ASCII bytes "message_". */
    constexpr message_pack_category() noexcept : error_category(0x6d6573736167655fULL) {}

    /** Reports the fixed category name.
        @return "webcpp.message_pack".
    */
    char const* name() const noexcept override { return "webcpp.message_pack"; }

    /** Returns the symbolic identifier of a code, or a fallback.
        @param n Code value.
        @return The enumerator name.
    */
    std::string message(int n) const override {
        static constexpr std::array names = {
            "success",
            "incomplete",
            "reserved_marker",
            "invalid_timestamp",
            "trailing_data",
            "depth_limit_exceeded",
            "input_limit_exceeded",
            "payload_limit_exceeded",
            "item_limit_exceeded",
            "element_limit_exceeded",
            "invalid_utf8",
            "type_mismatch",
            "integer_overflow",
            "key_not_found",
            "index_out_of_range",
            "invalid_state",
            "invalid_argument",
            "handler_error",
            "insufficient_buffer",
            "output_limit_exceeded",
            "count_mismatch",
            "length_overflow",
            "invalid_width",
            "workspace_exhausted",
            "allocation_failure",
            "unsupported_value",
            "missing_field",
            "unknown_field",
            "duplicate_key",
            "sink_rejected",
            "unordered_keys",
            "unsupported_shape",
        };
        if (n < 0 || static_cast<std::size_t>(n) >= std::size(names)) {
            return "unknown_error";
        }
        return names[static_cast<std::size_t>(n)];
    }
};

/** Single immutable category for every MessagePack failure. */
inline constexpr message_pack_category category_instance{};

}  // namespace detail

/** The category of every message_pack::errc value.
    @return A reference with static storage duration.
*/
[[nodiscard]] inline boost::system::error_category const& message_pack_category() noexcept {
    return detail::category_instance;
}

/** Convert a stable identifier to a Boost.System error code.
    @param code MessagePack status or failure.
    @return An error code in the webcpp.message_pack category.
*/
[[nodiscard]] inline boost::system::error_code make_error_code(errc code) noexcept {
    return {static_cast<int>(code), detail::category_instance};
}

/** A failure with the absolute byte offset where it was detected.

    The offset names the first byte of the token whose recognition failed,
    or the end of the input when a value was expected there. The structure
    retains neither the input nor any key.
*/
struct diagnostic {
    /** The reason, usually in the webcpp.message_pack category. */
    boost::system::error_code code{};
    /** Absolute byte offset from the beginning of the input. */
    std::size_t offset{};

    /** Compare reason and position.
        @return True when both are equal.
    */
    friend bool operator==(diagnostic const&, diagnostic const&) = default;
};

/** Handle a checked access to an unsuccessful result.
    @param d Stored diagnostic.
    @param loc Location of the invalid access.
    @note Without exceptions the program terminates.
*/
[[noreturn]] inline void throw_exception_from_error(diagnostic const& d,
                                                    boost::source_location const& loc) {
#ifdef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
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

}  // namespace webcpp::data_formats::message_pack

namespace boost::system {
/** Make message_pack::errc implicitly convertible to error_code. */
template <>
struct is_error_code_enum<webcpp::data_formats::message_pack::errc> : std::true_type {};
}  // namespace boost::system

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_ERROR_HPP
