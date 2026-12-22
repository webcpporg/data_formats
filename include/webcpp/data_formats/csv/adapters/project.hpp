// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ADAPTERS_PROJECT_HPP
#define WEBCPP_DATA_FORMATS_CSV_ADAPTERS_PROJECT_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/adapters/binding.hpp>
#include <webcpp/data_formats/csv/adapters/options.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/views.hpp>

#include <webcpp/wire/project.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <bitset>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace webcpp::data_formats::csv::adapters::detail {

/** How the fields of a data record find their members. */
enum class columns_by : std::uint8_t {
    /** By the header name of their column. */
    name,
    /** By their index, the members in declaration order. */
    position,
    /** Not at all: a record is a sequence of fields (row tables). */
    none,
};

/** A node of an indexed table with the policy of one projection.

    The node is what the shared projection navigates: a table holds rows, a
    row holds fields or keyed columns, a field holds a leaf.
*/
struct node {
    /** The table, row or field. */
    views::value_view value;
    /** Mapping options, alive for the projection. */
    read_options const* options{};
    /** How columns find members. */
    columns_by by{};
    /** The member names of a positional record, in declaration order. */
    std::span<std::string_view const> names;
};

/** The name of one column of a data record. */
struct column_key {
    /** Header name or resolved member name, unescaped. */
    std::string_view name;
};

/** Navigate indexed tables for webcpp::wire::project.

    A table node lists its data records (every record for a row table); a
    one-record destination reads the table's single data record and refuses
    any other count with record_count_mismatch. A data record lists its
    fields keyed by their header names, or by the member names in
    declaration order without a header; a field converts to a leaf with the
    same grammars as the direct reader. Counts come from the index, so they are
    exact.
*/
struct view_binding : wire_binding {
    /** The index counts what the input holds. */
    static constexpr bool validated_counts = true;

    /** The data records of a table, or the fields of a positional row.
        @param n Node.
        @return The count, or nothing for another kind.
    */
    static std::optional<std::size_t> element_count(node const& n) {
        if (n.value.is_table()) {
            return data_rows(n);
        }
        if (n.value.is_row() && n.by == columns_by::none) {
            return n.value.size();
        }
        return std::nullopt;
    }

    /** Visit the data records of a table or the fields of a positional row.
        @tparam F Callable taking a node and returning false to stop.
        @param n Node.
        @param f Callable.
        @param ec Set to type_mismatch for another kind.
    */
    template <class F>
    static void each_element(node const& n, F&& f, code& ec) {
        bool const sequence = n.value.is_table() || (n.value.is_row() && n.by == columns_by::none);
        if (!sequence) {
            ec = make_error_code(errc::type_mismatch);
            return;
        }
        for (std::size_t i = 0; i < n.value.size(); ++i) {
            auto const child = *n.value.at(i);
            if (n.value.is_table() && n.by != columns_by::none && is_header(child)) {
                continue;
            }
            if (!f(node{.value = child, .options = n.options, .by = n.by, .names = n.names})) {
                return;
            }
        }
    }

    /** Visit the keyed columns of a data record, or of the single data record of a table.
        @tparam F Callable taking a column_key and a field node, returning false to stop.
        @param n Node.
        @param f Callable.
        @param ec Set on a kind or count mismatch, or for an unknown column that is rejected.
    */
    template <class F>
    static void each_entry(node const& n, F&& f, code& ec) {
        if (n.by == columns_by::none || !(n.value.is_table() || n.value.is_row())) {
            ec = make_error_code(errc::type_mismatch);
            return;
        }
        auto const row = n.value.is_table() ? single_row(n) : std::optional(n.value);
        if (!row) {
            ec = make_error_code(errc::record_count_mismatch);
            return;
        }
        std::string scratch;
        for (std::size_t i = 0; i < row->size(); ++i) {
            auto const name = column_name(n, *row->try_as_row(), i, scratch);
            if (!name) {
                // A column past the header or past the members.
                if (n.options->unknown_columns == wire::unknown_keys::reject) {
                    ec = make_error_code(errc::unknown_field);
                    return;
                }
                continue;
            }
            auto const child =
                node{.value = *row->at(i), .options = n.options, .by = n.by, .names = n.names};
            if (!f(column_key{.name = *name}, child)) {
                return;
            }
        }
    }

    /** The name of a column.
        @param key Column key.
        @return Its name.
    */
    static std::optional<std::string_view> record_key(column_key const& key) noexcept {
        return key.name;
    }

    /** Convert a field to a leaf.
        @tparam T Leaf type.
        @param n Field node.
        @param out Assigned on success.
        @param ec Set on failure.
    */
    template <class T>
    static void read_leaf(node const& n, T& out, code& ec) {
        auto const f = n.value.try_as_field();
        if (!f) {
            ec = make_error_code(errc::type_mismatch);
            return;
        }
        if constexpr (std::same_as<T, std::string>) {
            out.clear();
            f->append_to(out);
        } else if constexpr (std::same_as<T, bool>) {
            assign(f->try_to_bool(n.options->booleans), out, ec);
        } else if constexpr (floating_target<T>) {
            assign(f->template try_to_floating<T>(), out, ec);
        } else {
            assign(f->template try_to_integer<T>(), out, ec);
        }
    }

private:
    template <class R, class T>
    static void assign(R const& r, T& out, code& ec) {
        if (r) {
            out = *r;
        } else {
            ec = r.error();
        }
    }

    static bool is_header(views::value_view const& row) {
        auto const r = row.try_as_row();
        return r && r->is_header();
    }

    static std::size_t data_rows(node const& n) {
        auto const all = n.value.size();
        if (n.by == columns_by::none || all == 0) {
            return all;
        }
        return is_header(*n.value.at(0)) ? all - 1 : all;
    }

    // The one data record of a table, or nothing for another count.
    static std::optional<views::value_view> single_row(node const& n) {
        if (data_rows(n) != 1) {
            return std::nullopt;
        }
        auto const first = *n.value.at(0);
        return is_header(first) ? *n.value.at(1) : first;
    }

    // The unescaped name of column i: from the header, or the member name.
    static std::optional<std::string_view> column_name(node const& n, views::row_view const& row,
                                                       std::size_t i, std::string& scratch) {
        if (n.by == columns_by::position) {
            return i < n.names.size() ? std::optional(n.names[i]) : std::nullopt;
        }
        auto const header = row.header();
        if (!header || i >= header->size()) {
            return std::nullopt;
        }
        auto const h = (*header)[i];
        if (auto const c = h.contiguous()) {
            return c;
        }
        scratch.clear();
        h.append_to(scratch);
        return std::string_view(scratch);
    }
};

/** Check a header against the members of a record before any data record.
    @tparam R Flat record.
    @param header Header record.
    @param unknown Policy for columns without a member.
    @return success, unknown_field, duplicate_key or missing_field.
*/
template <flat_record R>
errc check_header(views::row_view const& header, wire::unknown_keys unknown) {
    using schema = wire::record_schema<R, wire_binding>;
    std::bitset<schema::count> seen;
    std::string name;
    for (auto const field : header) {
        name.clear();
        field.append_to(name);
        auto const m = schema::find(name);
        if (m == schema::npos) {
            if (unknown == wire::unknown_keys::reject) {
                return errc::unknown_field;
            }
            continue;
        }
        if (seen.test(m)) {
            return errc::duplicate_key;
        }
        seen.set(m);
    }
    return seen.count() == schema::count ? errc::success : errc::missing_field;
}

/** The root node of a projection, with how its columns find members.

    Columns map by name when the node's table has a header, which is then
    checked against the record type; otherwise by position.
    @tparam T Table destination.
    @param v Table or record node.
    @param options Mapping options, alive for the projection.
    @param ec Set when the header does not fit the record.
    @return The root node.
*/
template <table_destination T>
node root_node(views::value_view v, read_options const& options, code& ec) {
    node root{.value = v, .options = &options, .by = columns_by::none, .names = {}};
    if constexpr (shape_of<T> != shape::rows) {
        using record = record_type<T>::type;
        std::optional<views::row_view> header;
        auto const row = v.is_table() && v.size() != 0 ? v.at(0)->try_as_row() : v.try_as_row();
        if (row) {
            header = row->header();
        }
        if (!header) {
            root.by = columns_by::position;
            root.names = wire::record_schema<record, wire_binding>::declared;
            return root;
        }
        root.by = columns_by::name;
        if (auto const e = check_header<record>(*header, options.unknown_columns);
            e != errc::success) {
            ec = make_error_code(e);
        }
    }
    return root;
}

/** What a projection starts from: a node or a whole document.
    @tparam N Candidate type.
*/
template <class N>
concept table_node = std::same_as<N, views::value_view> || std::same_as<N, views::document_view>;

}  // namespace webcpp::data_formats::csv::adapters::detail

namespace webcpp::data_formats::csv::adapters {

/** Project an indexed table, or one of its records, into a typed destination.

    The projection only navigates the index: it never parses again. A table
    node fills a sequence of records (its data records), a row table (every
    record, the header included) or a one-record destination (its single
    data record, record_count_mismatch otherwise). A record node fills a
    record. Columns map by header name when the table was read with a
    header, with the same header checks as the direct reader, and by position
    otherwise; fields convert with the same grammars. Strings are copied, so
    the result borrows nothing. A sequence destination is cleared and can
    hold a prefix of complete records after a failure; a record is assigned
    only after it converted completely.
    @tparam T Table destination.
    @param v A table or record node of a live document.
    @param out Destination disjoint from the document and its input.
    @param ec Cleared on success, otherwise the first failure.
    @param options Mapping policy; its dialect is not used, the document has its own.
*/
template <table_destination T>
void project(views::value_view v, T& out, boost::system::error_code& ec,
             read_options const& options = {}) {
    ec.clear();
    if (auto const b = csv::detail::validate(options.booleans); b != errc::success) {
        ec = make_error_code(b);
        return;
    }
    auto const root = detail::root_node<T>(v, options, ec);
    if (!ec) {
        wire::project<detail::view_binding>(
            root, out, ec, wire::project_options{.unknown = options.unknown_columns});
    }
}

/** Project a whole indexed table into a typed destination.
    @tparam T Table destination.
    @param doc A live document.
    @param out Destination disjoint from the document and its input.
    @param ec Cleared on success, otherwise the first failure.
    @param options Mapping policy.
*/
template <table_destination T>
void project(views::document_view const& doc, T& out, boost::system::error_code& ec,
             read_options const& options = {}) {
    adapters::project(doc.root(), out, ec, options);
}

/** Report a projection through a standard error code.
    @tparam T Table destination.
    @tparam Node A value_view or a document_view.
    @tparam Error std::error_code, deduced to exclude implicit conversions.
    @param v Node or document.
    @param out Destination.
    @param ec Cleared on success, otherwise the first failure.
    @param options Mapping policy.
*/
template <table_destination T, detail::table_node Node, std::same_as<std::error_code> Error>
void project(Node const& v, T& out, Error& ec, read_options const& options = {}) {
    boost::system::error_code tmp;
    adapters::project(v, out, tmp, options);
    ec = tmp;
}

#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
/** Project and raise a system error on failure.
    @tparam T Table destination.
    @tparam Node A value_view or a document_view.
    @param v Node or document.
    @param out Destination.
    @param options Mapping policy.
    @par Exceptions
    Throws boost::system::system_error with the first failure.
*/
template <table_destination T, detail::table_node Node>
void project(Node const& v, T& out, read_options const& options = {}) {
    boost::system::error_code ec;
    adapters::project(v, out, ec, options);
    if (ec) {
        boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
    }
}
#endif

}  // namespace webcpp::data_formats::csv::adapters

#endif  // WEBCPP_DATA_FORMATS_CSV_ADAPTERS_PROJECT_HPP
