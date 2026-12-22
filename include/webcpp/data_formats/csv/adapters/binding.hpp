// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ADAPTERS_BINDING_HPP
#define WEBCPP_DATA_FORMATS_CSV_ADAPTERS_BINDING_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/adapters/options.hpp>
#include <webcpp/data_formats/csv/detail/number.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/detail/utf8.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/names.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/mp11.hpp>
#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::csv::adapters {

/** Override the column name of one described data member for CSV only.

    Specialize this variable template before the first use of the enclosing
    type. The default null view defers to webcpp::wire::field_name and then
    to the described identifier. A non-null view selects an exact UTF-8 name.
    The same name is written in the header, matched against the header on
    input and used by projection and Codecs.
    @tparam Member Pointer to a described public data member.
*/
template <auto Member>
inline constexpr std::string_view field_name{};

namespace detail {

/** Error code shared by the adapters. */
using code = boost::system::error_code;

/** A machine integer the mapping converts exactly, at most 64 bits wide. */
template <class T>
concept integer_leaf = integer_target<T> && sizeof(T) <= 8;

/** A type one field converts to and from: text, an exact integer, a float or a bool.

    std::string is UTF-8 text. CSV has no binary, no null and no nesting, so
    std::vector<std::byte>, std::optional, records, sequences and maps are no
    leaves.
    @tparam T Candidate type.
*/
template <class T>
concept leaf_type =
    std::same_as<T, std::string> || integer_leaf<T> || floating_target<T> || std::same_as<T, bool>;

/** Bind CSV to the shared Wire schema, naming and destination rules.

    A record is a row whose columns are the resolved member names in
    declaration order; a sequence of records is a table. Leaves are text,
    exact integers, floats and bools. There are no dynamic maps: a column
    is never a key of a dynamic container. A record needs one member at
    least, because every CSV record has one field. Shared conditions keep
    the CSV codes that name them.
*/
struct wire_binding {
    /** The CSV override wins over webcpp::wire::field_name. */
    template <auto Member>
    static constexpr std::string_view override_name = adapters::field_name<Member>;

    /** Check the resolved key before any traversal.
        @param name Resolved name of a record member.
        @return True when the name is UTF-8.
    */
    static constexpr bool valid_name(std::string_view name) noexcept {
        return data_formats::detail::valid_utf8_text(name);
    }

    /** Leaves with one text form. */
    template <class T>
    static constexpr bool leaf = leaf_type<T>;

    /** No dynamic map has a table shape. */
    template <class K>
    static constexpr bool map_key = false;

    /** A record without members has no CSV row. */
    static constexpr bool allow_empty_records = false;

    /** Map a shared condition to the CSV code that names it.
        @param why Shared condition.
        @return A webcpp.csv code, or the webcpp.wire code for a condition CSV lacks.
    */
    static code error(wire::errc why) noexcept {
        switch (why) {
            case wire::errc::type_mismatch: return errc::type_mismatch;
            case wire::errc::integer_overflow: return errc::integer_overflow;
            case wire::errc::missing_field: return errc::missing_field;
            case wire::errc::unknown_field: return errc::unknown_field;
            case wire::errc::duplicate_key: return errc::duplicate_key;
            case wire::errc::sink_rejected: return errc::sink_rejected;
            case wire::errc::unsupported_value: return errc::unsupported_value;
            case wire::errc::invalid_text: return errc::invalid_utf8;
            case wire::errc::invalid_state: return errc::invalid_state;
            case wire::errc::insufficient_buffer: return errc::insufficient_buffer;
            case wire::errc::output_limit_exceeded: return errc::output_limit_exceeded;
            case wire::errc::stopped: return errc::handler_error;
            case wire::errc::unsupported_shape: return errc::unsupported_shape;
            default: return wire::make_error_code(why);
        }
    }
};

/** Whether every public member of a described record is a leaf.
    @tparam R Described record.
    @return True for a flat record.
*/
template <class R>
consteval bool all_leaves() {
    bool ok = true;
    boost::mp11::mp_for_each<wire::public_members<R>>([&](auto d) {
        using member_type = std::remove_cvref_t<decltype(std::declval<R&>().*d.pointer)>;
        ok = ok && leaf_type<member_type>;
    });
    return ok;
}

/** A described record of leaves: one row. */
template <class T>
concept flat_record = wire::record_for<T, wire_binding> && all_leaves<T>();

/** A sequence of leaves: one row whose fields are positional. */
template <class T>
concept field_row =
    wire::sequence_for<T, wire_binding> && leaf_type<std::ranges::range_value_t<T const>>;

/** A sequence of flat records: a table whose columns are the member names. */
template <class T>
concept record_table =
    wire::sequence_for<T, wire_binding> && flat_record<std::ranges::range_value_t<T const>>;

/** A sequence of field rows: a table of positional rows, the header row included. */
template <class T>
concept row_table =
    wire::sequence_for<T, wire_binding> && field_row<std::ranges::range_value_t<T const>>;

/** The table shapes of the typed mapping. */
enum class shape : std::uint8_t {
    /** One flat record: a table of exactly one data record. */
    record,
    /** A sequence of flat records: one data record each. */
    records,
    /** A sequence of field rows: one record each, the header included. */
    rows,
};

/** The record type of a record shape. */
template <class T>
struct record_type {
    /** The record itself. */
    using type = T;
};

/** The element record of a record table. */
template <record_table T>
struct record_type<T> {
    /** The element type. */
    using type = std::ranges::range_value_t<T const>;
};

/** Convert the complete text of a field into a leaf.
    @tparam M Leaf type.
    @param text Unescaped value.
    @param booleans Spellings of bool.
    @param out Assigned on success.
    @return success or the conversion failure.
*/
template <leaf_type M>
errc read_text(std::string_view text, bool_text const& booleans, M& out) {
    if constexpr (std::same_as<M, std::string>) {
        out.assign(text);
        return errc::success;
    } else if constexpr (std::same_as<M, bool>) {
        return csv::detail::parse_bool(text, booleans, out);
    } else if constexpr (floating_target<M>) {
        return csv::detail::parse_floating(text, out);
    } else {
        return csv::detail::parse_integer(text, out);
    }
}

/** Convert the complete text of a field into the generic event of a leaf.

    The event carries the converted value, so that the shared typed input
    assigns it with its own exact range and width checks. Text stays text.
    @tparam M Leaf type of the destination.
    @param text Unescaped value; a text event borrows it.
    @param booleans Spellings of bool.
    @param e Set to the event on success.
    @return success or the conversion failure.
*/
template <leaf_type M>
errc text_event(std::string_view text, bool_text const& booleans, wire::event& e) {
    if constexpr (std::same_as<M, std::string>) {
        e = wire::make_text(text);
        return errc::success;
    } else {
        M value{};
        if (auto const r = read_text(text, booleans, value); r != errc::success) {
            return r;
        }
        e = {};
        if constexpr (std::same_as<M, bool>) {
            e.kind = wire::event_kind::boolean;
            e.argument = value ? 1 : 0;
        } else if constexpr (floating_target<M>) {
            e.kind = wire::event_kind::floating;
            e.width = sizeof(M) * 8;
            e.argument = csv::detail::bits_of(value);
            e.number = static_cast<double>(value);
        } else if constexpr (std::is_signed_v<M>) {
            e = wire::make_integer(static_cast<std::int64_t>(value));
        } else {
            e = wire::make_unsigned(static_cast<std::uint64_t>(value));
        }
        return errc::success;
    }
}

/** The text of a leaf.
    @tparam M Leaf type.
    @param value Leaf; a string is borrowed.
    @param booleans Spellings of bool.
    @param buffer Storage of a number's text.
    @param text Set to the text on success.
    @return success, unsupported_value for a bool without spellings or a NaN
    with a payload, invalid_argument for invalid spellings.
*/
template <leaf_type M>
errc write_text(M const& value, bool_text const& booleans, csv::detail::number_text& buffer,
                std::string_view& text) {
    if constexpr (std::same_as<M, std::string>) {
        text = value;
        return errc::success;
    } else if constexpr (std::same_as<M, bool>) {
        return csv::detail::format_bool(value, booleans, text);
    } else if constexpr (floating_target<M>) {
        return csv::detail::format_floating(value, buffer, text);
    } else {
        text = csv::detail::format_integer(value, buffer);
        return errc::success;
    }
}

}  // namespace detail

}  // namespace webcpp::data_formats::csv::adapters

namespace webcpp::data_formats::csv {

/** A value with a table shape: what the serializer and Codecs write.

    One flat described record (a table of one data record), a sequence of
    flat records, or a sequence of sequences of leaves (positional rows).
    A flat record has only leaf members: std::string, integers up to 64
    bits, float, double and bool. Nested records, sequences and maps inside
    a row, binary members and dynamic maps have no CSV form and are refused
    at compile time.
    @tparam T Candidate type.
*/
template <class T>
concept table_source = adapters::detail::flat_record<T> || adapters::detail::record_table<T> ||
                       adapters::detail::row_table<T>;

/** A table shape the typed readers fill: parser_for, project and Codecs.

    It is a table_source whose sequences can be cleared and appended to
    and whose records and leaves are default constructible.
    @tparam T Candidate type.
*/
template <class T>
concept table_destination =
    table_source<T> && wire::destination_for<T, adapters::detail::wire_binding>;

}  // namespace webcpp::data_formats::csv

namespace webcpp::data_formats::csv::adapters::detail {

/** The shape of a table source.
    @tparam T A table_source.
*/
template <table_source T>
inline constexpr shape shape_of = [] {
    if constexpr (flat_record<T>) {
        return shape::record;
    } else if constexpr (record_table<T>) {
        return shape::records;
    } else {
        return shape::rows;
    }
}();

}  // namespace webcpp::data_formats::csv::adapters::detail

#endif  // WEBCPP_DATA_FORMATS_CSV_ADAPTERS_BINDING_HPP
