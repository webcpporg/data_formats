// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ERROR_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ERROR_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <boost/system/error_code.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace webcpp::data_formats::cbor {

/** Stable nonzero CBOR failure identifiers that are never reused. */
enum class errc : int {
    /** The input ends before the item is complete. */
    unexpected_eof = 1,
    /** The initial byte uses reserved additional information. */
    reserved_additional_info = 2,
    /** A break occurs outside its permitted container boundary. */
    unexpected_break = 3,
    /** A type that cannot be indefinite requests that form. */
    invalid_indefinite_length = 4,
    /** An encoded chunk has the wrong type or is indefinite. */
    invalid_string_chunk = 5,
    /** A simple value uses a reserved encoding. */
    invalid_simple_value = 6,
    /** Text is not a sequence of Unicode scalar values in UTF-8. */
    invalid_utf8 = 7,
    /** Bytes remain after the required single root. */
    trailing_data = 8,
    /** A typed operation does not match the value kind. */
    type_mismatch = 9,
    /** An exact conversion or position is outside its range. */
    number_out_of_range = 10,
    /** An indefinite string cannot expose one payload span. */
    non_contiguous = 11,
    /** Two keys are equal under the selected equivalence. */
    duplicate_key = 12,
    /** A supported tag has invalid content. */
    invalid_tag_content = 13,
    /** The selected encoding profile is violated. */
    non_deterministic_encoding = 14,
    /** The inherited nesting capacity is exceeded. */
    depth_limit = 15,
    /** The per-item tag limit is exceeded. */
    tag_limit = 16,
    /** An operation exceeds its input, string or work budget. */
    size_limit = 17,
    /** Caller-owned working storage is insufficient. */
    workspace_too_small = 18,
    /** Caller-owned output storage is insufficient. */
    output_too_small = 19,
    /** An operation is invalid in the current state. */
    invalid_state = 20,
    /** Runtime options exceed compile-time capacities. */
    invalid_options = 21,
    /** A destination or policy cannot represent the value. */
    unsupported_representation = 22,
};

namespace detail {

/** Returns a static error spelling without allocating. */
inline const char* error_name(int value) noexcept {
    switch (static_cast<errc>(value)) {
        case errc::unexpected_eof: return "unexpected_eof";
        case errc::reserved_additional_info: return "reserved_additional_info";
        case errc::unexpected_break: return "unexpected_break";
        case errc::invalid_indefinite_length: return "invalid_indefinite_length";
        case errc::invalid_string_chunk: return "invalid_string_chunk";
        case errc::invalid_simple_value: return "invalid_simple_value";
        case errc::invalid_utf8: return "invalid_utf8";
        case errc::trailing_data: return "trailing_data";
        case errc::type_mismatch: return "type_mismatch";
        case errc::number_out_of_range: return "number_out_of_range";
        case errc::non_contiguous: return "non_contiguous";
        case errc::duplicate_key: return "duplicate_key";
        case errc::invalid_tag_content: return "invalid_tag_content";
        case errc::non_deterministic_encoding: return "non_deterministic_encoding";
        case errc::depth_limit: return "depth_limit";
        case errc::tag_limit: return "tag_limit";
        case errc::size_limit: return "size_limit";
        case errc::workspace_too_small: return "workspace_too_small";
        case errc::output_too_small: return "output_too_small";
        case errc::invalid_state: return "invalid_state";
        case errc::invalid_options: return "invalid_options";
        case errc::unsupported_representation: return "unsupported_representation";
    }
    return "unknown_error";
}

/** Immutable Boost.System category with an identity derived from ASCII cbor. */
class category final : public boost::system::error_category {
public:
    /** Constructs the fixed category identity. */
    constexpr category() noexcept : boost::system::error_category(0x63626f7200000000ULL) {}

    /** Returns the category name. */
    const char* name() const noexcept override { return "webcpp.cbor"; }

    /** Returns an owning diagnostic spelling when explicitly requested. */
    std::string message(int value) const override { return error_name(value); }

    /** Copies a terminated spelling into caller storage without allocating. */
    const char* message(int value, char* buffer, std::size_t size) const noexcept override {
        const char* text = error_name(value);
        if (buffer != nullptr && size != 0) {
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            const auto length = (std::min)(std::strlen(text), size - 1);
            std::memcpy(buffer, text, length);
            buffer[length] = '\0';
        }
        return text;
    }
};

/** The immutable category object. */
inline constexpr category the_category{};

}  // namespace detail

/** Returns the immutable CBOR error category.
 @return The category named webcpp.cbor.
*/
inline const boost::system::error_category& error_category() noexcept {
    return detail::the_category;
}

/** Creates a native CBOR error code.
 @param value The stable error identifier.
 @return The matching error code in the CBOR category.
*/
inline boost::system::error_code make_error_code(errc value) noexcept {
    return {static_cast<int>(value), error_category()};
}

}  // namespace webcpp::data_formats::cbor

namespace boost::system {
/** Enables implicit error_code conversion for CBOR errors. */
template <>
struct is_error_code_enum<webcpp::data_formats::cbor::errc> : std::true_type {};
}  // namespace boost::system

#endif  // WEBCPP_DATA_FORMATS_CBOR_ERROR_HPP
