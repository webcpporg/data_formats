// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_VIEWS_VALUE_HPP
#define WEBCPP_DATA_FORMATS_CSV_VIEWS_VALUE_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/views/field.hpp>
#include <webcpp/data_formats/csv/views/row.hpp>

#include <boost/system/result.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace webcpp::data_formats::csv::views {

/** The three kinds of node of an indexed table. */
enum class node_kind : std::uint8_t {
    /** The table: a sequence of records. */
    table,
    /** A record: a sequence of fields, one at least. */
    row,
    /** A field: text. */
    field,
};

/** One node of an indexed table, whatever its kind.

    It is the uniform handle that generic algorithms navigate: a table holds
    records, a record holds fields, a field holds text. Like rows and fields,
    it borrows the input and the index storage, not the document object.
*/
class value_view {
    friend class document_view;

    detail::table_ref table_{};
    std::size_t first_{};
    std::size_t count_{};
    std::size_t field_{};
    node_kind kind_{};

    value_view(detail::table_ref const& t, node_kind kind, std::size_t first, std::size_t count,
               std::size_t field) noexcept
        : table_(t), first_(first), count_(count), field_(field), kind_(kind) {}

    [[nodiscard]] row_view row() const noexcept { return row_range(table_, first_, 1)[0]; }

public:
    /** A singular node; only assignment is valid. */
    value_view() = default;

    /** The kind of node.
        @return table, row or field.
    */
    [[nodiscard]] node_kind kind() const noexcept { return kind_; }

    /** Whether the node is the table.
        @return True for a table.
    */
    [[nodiscard]] bool is_table() const noexcept { return kind_ == node_kind::table; }

    /** Whether the node is a record.
        @return True for a row.
    */
    [[nodiscard]] bool is_row() const noexcept { return kind_ == node_kind::row; }

    /** Whether the node is a field.
        @return True for a field.
    */
    [[nodiscard]] bool is_field() const noexcept { return kind_ == node_kind::field; }

    /** Number of children: records of a table, fields of a row, none for a field.
        @return The count.
    */
    [[nodiscard]] std::size_t size() const noexcept {
        switch (kind_) {
            case node_kind::table: return count_;
            case node_kind::row: return row().size();
            case node_kind::field: return 0;
        }
        return 0;
    }

    /** A child node with a range check.
        @param i Child index.
        @return The record or field, type_mismatch for a field, or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::size_t i) const noexcept {
        if (kind_ == node_kind::field) {
            return make_error_code(errc::type_mismatch);
        }
        if (i >= size()) {
            return make_error_code(errc::index_out_of_range);
        }
        if (kind_ == node_kind::table) {
            return value_view(table_, node_kind::row, first_ + i, 1, 0);
        }
        return value_view(table_, node_kind::field, first_, 1, i);
    }

    /** The records of a table.
        @return The range, or type_mismatch for another kind.
    */
    [[nodiscard]] boost::system::result<row_range> try_as_table() const noexcept {
        if (kind_ != node_kind::table) {
            return make_error_code(errc::type_mismatch);
        }
        return row_range(table_, first_, count_);
    }

    /** A record.
        @return The row, or type_mismatch for another kind.
    */
    [[nodiscard]] boost::system::result<row_view> try_as_row() const noexcept {
        if (kind_ != node_kind::row) {
            return make_error_code(errc::type_mismatch);
        }
        return row();
    }

    /** A field.
        @return The field, or type_mismatch for another kind.
    */
    [[nodiscard]] boost::system::result<field_view> try_as_field() const noexcept {
        if (kind_ != node_kind::field) {
            return make_error_code(errc::type_mismatch);
        }
        return row()[field_];
    }

    /** The exact original interval of the node.

        A field is its raw slice, quotes included; a record includes its line
        break; a table spans its records, from the first record's first byte
        to the end of the last one, and is empty without records.
        @return Borrowed input bytes.
    */
    [[nodiscard]] std::string_view encoded_bytes() const noexcept {
        switch (kind_) {
            case node_kind::field: return row()[field_].encoded_bytes();
            case node_kind::row: return row().terminated_bytes();
            case node_kind::table: break;
        }
        if (count_ == 0) {
            return {};
        }
        row_range const records(table_, first_, count_);
        // The row slices have distinct checked iterator ranges. Use source offsets.
        auto const first = records[0].offset();
        auto const last = records[count_ - 1];
        auto const end = last.offset() + last.terminated_bytes().size();
        return {table_.source.data() + first, end - first};
    }
};

}  // namespace webcpp::data_formats::csv::views

#endif  // WEBCPP_DATA_FORMATS_CSV_VIEWS_VALUE_HPP
