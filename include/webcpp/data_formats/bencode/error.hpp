// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_ERROR_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_ERROR_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <array>
#include <boost/system/error_code.hpp>
#include <string>
#include <type_traits>
#include <webcpp/data_formats/bencode/types.hpp>

namespace webcpp::data_formats::bencode {

/** Stable failure identifiers, with zero reserved for success. */
enum class errc : int {
    /** The operation succeeded. */
    success = 0,
    /** An unexpected marker appeared at a value boundary. */
    invalid_token = 1,
    /** The integer spelling is invalid. */
    invalid_integer = 2,
    /** The number exceeds the destination range. */
    integer_overflow = 3,
    /** A byte string has an invalid length field. */
    invalid_string_length = 4,
    /** The input ended inside a byte payload. */
    incomplete_string = 5,
    /** The input ended before completing the document. */
    incomplete_document = 6,
    /** A dictionary key or its associated value is missing or invalid. */
    invalid_dictionary_key = 7,
    /** A key sorts before its predecessor. */
    unordered_dictionary_keys = 8,
    /** A dictionary contains a repeated key. */
    duplicate_dictionary_key = 9,
    /** The input violates the selected canonical profile. */
    non_canonical_encoding = 10,
    /** Extra bytes follow the complete root. */
    trailing_data = 11,
    /** The nesting budget was exceeded. */
    depth_limit_exceeded = 12,
    /** A size budget was exceeded. */
    size_limit_exceeded = 13,
    /** The number of values and keys exceeded the configured limit. */
    token_limit_exceeded = 14,
    /** A decimal field has too many digits. */
    digit_limit_exceeded = 15,
    /** A container exceeds the allowed number of members. */
    element_limit_exceeded = 16,
    /** The destination lacks space for the requested operation. */
    insufficient_buffer = 17,
    /** The value has a different wire kind. */
    type_mismatch = 18,
    /** The dictionary has no such key. */
    key_not_found = 19,
    /** The requested position is outside the sequence. */
    index_out_of_range = 20,
    /** Storage allocation failed. */
    allocation_failure = 21,
    /** The requested operation is invalid in the current state. */
    invalid_state = 22,
    /** An event receiver stopped or failed. */
    handler_error = 23,
    /** A destination refused the output. */
    sink_error = 24,
    /** The selected conversion could not represent the value. */
    conversion_failed = 25,
    /** The arguments are incompatible with the operation. */
    invalid_argument = 26,
    /** An explicit length disagrees with the expected size. */
    invalid_length = 27,
    /** The serialized output exceeds the configured byte budget. */
    output_limit_exceeded = 28,
    /** Caller or local scratch storage is exhausted. */
    workspace_exhausted = 29,
};

namespace detail {

/** Boost.System category for stable Bencode error identifiers. */
class bencode_category final : public boost::system::error_category {
public:
    /** Binds the shared category identity. */
    constexpr bencode_category() noexcept : error_category(0x62656e636f646500ULL) {}

    /** Reports the fixed category name. */
    char const* name() const noexcept override { return "webcpp.bencode"; }

    /** Returns the symbolic identifier or an unknown-code fallback. */
    std::string message(int n) const override {
        static constexpr std::array names{
            "success",
            "invalid_token",
            "invalid_integer",
            "integer_overflow",
            "invalid_string_length",
            "incomplete_string",
            "incomplete_document",
            "invalid_dictionary_key",
            "unordered_dictionary_keys",
            "duplicate_dictionary_key",
            "non_canonical_encoding",
            "trailing_data",
            "depth_limit_exceeded",
            "size_limit_exceeded",
            "token_limit_exceeded",
            "digit_limit_exceeded",
            "element_limit_exceeded",
            "insufficient_buffer",
            "type_mismatch",
            "key_not_found",
            "index_out_of_range",
            "allocation_failure",
            "invalid_state",
            "handler_error",
            "sink_error",
            "conversion_failed",
            "invalid_argument",
            "invalid_length",
            "output_limit_exceeded",
            "workspace_exhausted",
        };
        if (n < 0 || static_cast<std::size_t>(n) >= names.size()) {
            return "unknown_error";
        }
        return names[static_cast<std::size_t>(n)];
    }
};

/** Single immutable category for all Bencode diagnostics. */
inline constexpr bencode_category category_instance{};

}  // namespace detail

/** Convert a stable identifier to the Bencode error category.
 @param code Bencode status or failure.
 @return An error code in the webcpp.bencode category.
*/
inline boost::system::error_code make_error_code(errc code) noexcept {
    return {static_cast<int>(code), detail::category_instance};
}

}  // namespace webcpp::data_formats::bencode

namespace boost::system {
template <>
struct is_error_code_enum<webcpp::data_formats::bencode::errc> : std::true_type {};
}  // namespace boost::system

#endif  // WEBCPP_DATA_FORMATS_BENCODE_ERROR_HPP
