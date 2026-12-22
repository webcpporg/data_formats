// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ERROR_HPP
#define WEBCPP_DATA_FORMATS_CSV_ERROR_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <boost/system/error_category.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/is_error_code_enum.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <type_traits>

namespace webcpp::data_formats::csv {

/** Stable failure identifiers, with zero reserved for success.

    The values never change once published. Grammar errors name the rule of
    RFC 4180 or of the selected dialect that the input breaks; limit errors
    name the budget of `limits`; the remaining values report misuse,
    resources and conversions.
*/
enum class errc : int {
    /** The operation succeeded. */
    success = 0,
    /** A carriage return outside quotes is not followed by a line feed. */
    bare_cr = 1,
    /** A line feed outside quotes ends a record in a dialect that requires CRLF. */
    bare_lf = 2,
    /** A quote character appears inside an unquoted field. */
    quote_in_unquoted_field = 3,
    /** A closing quote is followed by something other than a delimiter, a line break or the end. */
    unexpected_after_quote = 4,
    /** The input ends inside a quoted field. */
    unterminated_quote = 5,
    /** A field is not well-formed UTF-8. */
    invalid_utf8 = 6,
    /** A field holds a control character the dialect does not admit. */
    control_character = 7,
    /** The input starts with a UTF-8 byte order mark the dialect rejects. */
    unexpected_bom = 8,
    /** A record has a different number of fields than the first record. */
    field_count_mismatch = 9,
    /** A record ends with an empty unquoted field the dialect rejects. */
    trailing_delimiter = 10,
    /** The last record has no line break in a dialect that requires one. */
    missing_final_terminator = 11,
    /** The dialect declares a header but the input holds no record. */
    missing_header = 12,
    /** Two header names are equal in a dialect that requires unique names. */
    duplicate_header = 13,
    /** The input exceeds `limits::max_input_bytes`. */
    input_limit_exceeded = 14,
    /** A record exceeds `limits::max_record_bytes`. */
    record_limit_exceeded = 15,
    /** A field exceeds `limits::max_field_bytes`. */
    field_limit_exceeded = 16,
    /** A record exceeds `limits::max_fields`. */
    too_many_fields = 17,
    /** The table exceeds `limits::max_records`. */
    too_many_records = 18,
    /** The header names exceed `limits::max_header_bytes`. */
    header_limit_exceeded = 19,
    /** The dialect is inconsistent, for example a delimiter equal to the quote. */
    invalid_dialect = 20,
    /** The operation is invalid in the current state of the object. */
    invalid_state = 21,
    /** An event receiver stopped or failed. */
    handler_error = 22,
    /** Storage allocation failed. */
    allocation_failure = 23,
    /** Caller-supplied index storage is exhausted. */
    workspace_exhausted = 24,
    /** A caller buffer cannot hold the requested output. */
    insufficient_buffer = 25,
    /** The output would exceed the configured byte budget. */
    output_limit_exceeded = 26,
    /** A record without fields cannot be written: every record has one field at least. */
    empty_row = 27,
    /** The dialect would read the written empty table back as a non-empty one. */
    empty_table = 28,
    /** An argument is outside the domain of the operation. */
    invalid_argument = 29,
    /** The field text cannot initialize the destination type. */
    type_mismatch = 30,
    /** A well-formed integer is outside the range of the destination type. */
    integer_overflow = 31,
    /** A record lacks a column the destination requires. */
    missing_field = 32,
    /** A record holds a column the destination does not describe. */
    unknown_field = 33,
    /** A mapped record or map receives the same key twice. */
    duplicate_key = 34,
    /** The destination refused a complete element. */
    sink_rejected = 35,
    /** A legal value has no lossless representation in the target. */
    unsupported_value = 36,
    /** The source shape cannot be expressed as a table. */
    unsupported_shape = 37,
    /** A media type parameter list is malformed or names an unknown parameter. */
    invalid_media_type = 38,
    /** The media type names a charset other than UTF-8 or US-ASCII. */
    unsupported_charset = 39,
    /** A row or field position is outside the table. */
    index_out_of_range = 40,
    /** A one-record destination or source meets a table with another number of data records. */
    record_count_mismatch = 41,
    /** An RFC 7111 fragment identifier does not follow its grammar. */
    invalid_fragment = 42,
};

namespace detail {

/** Boost.System category for stable CSV error identifiers. */
class csv_category final : public boost::system::error_category {
public:
    /** Binds the stable category identity, "csv" in ASCII. */
    constexpr csv_category() noexcept : error_category(0x6373760000000000ULL) {}

    /** Reports the fixed category name. */
    char const* name() const noexcept override { return "webcpp.csv"; }

    /** Returns the symbolic identifier or an unknown-code fallback. */
    std::string message(int n) const override {
        static constexpr auto names = std::to_array<char const*>({
            "success",
            "bare_cr",
            "bare_lf",
            "quote_in_unquoted_field",
            "unexpected_after_quote",
            "unterminated_quote",
            "invalid_utf8",
            "control_character",
            "unexpected_bom",
            "field_count_mismatch",
            "trailing_delimiter",
            "missing_final_terminator",
            "missing_header",
            "duplicate_header",
            "input_limit_exceeded",
            "record_limit_exceeded",
            "field_limit_exceeded",
            "too_many_fields",
            "too_many_records",
            "header_limit_exceeded",
            "invalid_dialect",
            "invalid_state",
            "handler_error",
            "allocation_failure",
            "workspace_exhausted",
            "insufficient_buffer",
            "output_limit_exceeded",
            "empty_row",
            "empty_table",
            "invalid_argument",
            "type_mismatch",
            "integer_overflow",
            "missing_field",
            "unknown_field",
            "duplicate_key",
            "sink_rejected",
            "unsupported_value",
            "unsupported_shape",
            "invalid_media_type",
            "unsupported_charset",
            "index_out_of_range",
            "record_count_mismatch",
            "invalid_fragment",
        });
        if (n < 0 || static_cast<std::size_t>(n) >= names.size()) {
            return "unknown_error";
        }
        return names[static_cast<std::size_t>(n)];
    }
};

/** Single immutable category for all CSV diagnostics. */
inline constexpr csv_category category_instance{};

}  // namespace detail

/** The category of every csv::errc value.
    @return A reference with static storage duration.
*/
[[nodiscard]] inline boost::system::error_category const& csv_category() noexcept {
    return detail::category_instance;
}

/** Convert a stable identifier to the CSV error category.
    @param code CSV status or failure.
    @return An error code in the webcpp.csv category.
*/
[[nodiscard]] inline boost::system::error_code make_error_code(errc code) noexcept {
    return {static_cast<int>(code), detail::category_instance};
}

}  // namespace webcpp::data_formats::csv

namespace boost::system {
/** Make csv::errc implicitly convertible to error_code. */
template <>
struct is_error_code_enum<webcpp::data_formats::csv::errc> : std::true_type {};
}  // namespace boost::system

#endif  // WEBCPP_DATA_FORMATS_CSV_ERROR_HPP
