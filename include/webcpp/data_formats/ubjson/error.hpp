// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ERROR_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ERROR_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_category.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/is_error_code_enum.hpp>
#include <boost/system/system_error.hpp>
#include <boost/throw_exception.hpp>

#include <array>
#include <cstddef>
#include <exception>
#include <string>
#include <type_traits>

namespace webcpp::data_formats::ubjson {

/** Stable failure identifiers of the UBJSON library, with zero for success.

    The values never change and are never reused. Grammar errors come from
    the token machine and carry the absolute offset of the offending byte.
*/
enum class errc : int {
    /** No failure. */
    success = 0,
    /** A byte at a value position is not a value marker. */
    invalid_marker = 1,
    /** A closing marker does not close the innermost unsized container. */
    unexpected_close = 2,
    /** An object closed while a key still waits for its value. */
    missing_value = 3,
    /** An object key position holds something other than a key. */
    key_expected = 4,
    /** A length or count is not introduced by i, U, I, l or L. */
    invalid_length = 5,
    /** A length or count is negative. */
    negative_length = 6,
    /** The optimized type after $ is not a value or container marker. */
    invalid_container_type = 7,
    /** An optimized type is not followed by a count. */
    missing_count = 8,
    /** A char value is above 127. */
    invalid_char = 9,
    /** A string or key is not well-formed UTF-8. */
    invalid_utf8 = 10,
    /** A high-precision number is not a JSON number. */
    invalid_number = 11,
    /** The input ended before the value was complete. */
    incomplete = 12,
    /** Bytes other than no-op follow the complete root. */
    trailing_data = 13,
    /** The nesting budget was exceeded. */
    depth_limit_exceeded = 14,
    /** One string, key or high-precision number is longer than allowed or addressable. */
    size_limit_exceeded = 15,
    /** A container declares or holds more elements than allowed. */
    element_limit_exceeded = 16,
    /** One root holds more values and keys than allowed. */
    value_limit_exceeded = 17,
    /** One root spans more input bytes than allowed. */
    document_limit_exceeded = 18,
    /** The value has a different kind than requested. */
    type_mismatch = 19,
    /** An integer is outside the range of the requested type. */
    integer_overflow = 20,
    /** A legal value has no lossless representation in the requested form. */
    unsupported_value = 21,
    /** The object has no such key. */
    key_not_found = 22,
    /** The position is outside the array. */
    index_out_of_range = 23,
    /** Caller-supplied storage is exhausted. */
    workspace_exhausted = 24,
    /** Storage allocation failed. */
    allocation_failure = 25,
    /** The arguments are incompatible with the operation. */
    invalid_argument = 26,
    /** The operation is not valid in the current state. */
    invalid_state = 27,
    /** A handler refused an event without its own error code. */
    handler_error = 28,
    /** A key is supplied outside an object or where a value is required. */
    unexpected_key = 29,
    /** A counted container receives more or fewer elements than declared. */
    count_mismatch = 30,
    /** The output would exceed the configured byte budget. */
    output_limit_exceeded = 31,
    /** A closed record lacks a described field. */
    missing_field = 32,
    /** A closed record holds a field it does not describe. */
    unknown_field = 33,
    /** A record or map holds the same key twice. */
    duplicate_key = 34,
    /** The destination refused a complete element or entry. */
    sink_rejected = 35,
};

namespace detail {

/** Boost.System category of the UBJSON identifiers. */
class ubjson_category final : public boost::system::error_category {
public:
    /** Binds the fixed identity spelled from the ASCII name "ubjson". */
    constexpr ubjson_category() noexcept : error_category(0x75626a736f6e0000ULL) {}

    /** Reports the fixed category name. */
    char const* name() const noexcept override { return "webcpp.ubjson"; }

    /** Returns the symbolic identifier of a code, or a fallback. */
    std::string message(int n) const override {
        static constexpr auto names = std::to_array<char const*>({
            "success",
            "invalid_marker",
            "unexpected_close",
            "missing_value",
            "key_expected",
            "invalid_length",
            "negative_length",
            "invalid_container_type",
            "missing_count",
            "invalid_char",
            "invalid_utf8",
            "invalid_number",
            "incomplete",
            "trailing_data",
            "depth_limit_exceeded",
            "size_limit_exceeded",
            "element_limit_exceeded",
            "value_limit_exceeded",
            "document_limit_exceeded",
            "type_mismatch",
            "integer_overflow",
            "unsupported_value",
            "key_not_found",
            "index_out_of_range",
            "workspace_exhausted",
            "allocation_failure",
            "invalid_argument",
            "invalid_state",
            "handler_error",
            "unexpected_key",
            "count_mismatch",
            "output_limit_exceeded",
            "missing_field",
            "unknown_field",
            "duplicate_key",
            "sink_rejected",
        });
        if (n < 0 || static_cast<std::size_t>(n) >= names.size()) {
            return "unknown ubjson error";
        }
        return names[static_cast<std::size_t>(n)];
    }
};

/** Single immutable category for every UBJSON identifier. */
inline constexpr ubjson_category category_instance{};

}  // namespace detail

/** The category of every ubjson::errc value.
    @return A reference with static storage duration.
*/
[[nodiscard]] inline boost::system::error_category const& ubjson_category() noexcept {
    return detail::category_instance;
}

/** Convert an identifier to a Boost.System error code.
    @param code UBJSON identifier.
    @return The code in the webcpp.ubjson category.
*/
[[nodiscard]] inline boost::system::error_code make_error_code(errc code) noexcept {
    return {static_cast<int>(code), detail::category_instance};
}

/** A failure with the absolute input offset where it was detected.

    Parsing results carry this pair so that a caller can locate a malformed
    byte without keeping the parser alive. It retains no input.
*/
struct diagnostic {
    /** The failure, usually in the webcpp.ubjson category. */
    boost::system::error_code code{};
    /** Absolute offset of the offending byte, or of the end of a truncated input. */
    std::size_t offset{};
};

/** Report a failed result access.

    Found by argument-dependent lookup from boost::system::result. Builds
    without exceptions terminate instead.
    @param d Stored failure.
    @param loc Location of the invalid access.
*/
[[noreturn]] inline void throw_exception_from_error(diagnostic const& d,
                                                    boost::source_location const& loc) {
#ifdef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    static_cast<void>(d);
    static_cast<void>(loc);
    std::terminate();
#else
    boost::throw_exception(boost::system::system_error(d.code), loc);
#endif
}

}  // namespace webcpp::data_formats::ubjson

namespace boost::system {
/** Make ubjson::errc implicitly convertible to error_code. */
template <>
struct is_error_code_enum<webcpp::data_formats::ubjson::errc> : std::true_type {};
}  // namespace boost::system

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ERROR_HPP
