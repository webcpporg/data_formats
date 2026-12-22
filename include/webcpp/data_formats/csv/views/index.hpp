// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_VIEWS_INDEX_HPP
#define WEBCPP_DATA_FORMATS_CSV_VIEWS_INDEX_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/detail/header_names.hpp>
#include <webcpp/data_formats/csv/detail/machine.hpp>
#include <webcpp/data_formats/csv/diagnostic.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/options.hpp>
#include <webcpp/data_formats/csv/source.hpp>
#include <webcpp/data_formats/csv/views/field.hpp>
#include <webcpp/data_formats/csv/views/row.hpp>
#include <webcpp/data_formats/csv/views/value.hpp>

#include <concepts>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace webcpp::data_formats::csv::views {

namespace detail {
struct index_builder;
}  // namespace detail

/** A move-only index of one complete table over a stable buffer.

    The index holds one slot per record and one per field, in caller storage
    or in vectors of a caller-selected memory resource. The input bytes, the
    resource and any caller storage outlive the document and every row or
    field taken from it. Rows and fields refer to the storage, not to the
    document object: moving the document keeps them valid, destroying it
    does not. A temporary document cannot lend its rows.
*/
class document_view {
    friend struct detail::index_builder;

    // The slots of an index in vectors of a memory resource, constructed
    // with the first slot. An index in caller storage constructs none: a
    // standard library may allocate when it constructs or moves a container
    // (the MSVC STL's checked iterators allocate a proxy through the
    // container's allocator, in its noexcept constructors as well), and
    // caller storage allocates nothing.
    struct owned_index {
        std::pmr::vector<row_record> rows;
        std::pmr::vector<field_record> fields;

        explicit owned_index(std::pmr::memory_resource* resource)
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
            : rows(csv::detail::checked_resource(resource)),
              fields(csv::detail::checked_resource(resource)){}
#else
            : rows(resource), fields(resource) {
        }
#endif
    };

    detail::table_ref table_{};
    std::size_t records_{};
    std::size_t fields_{};
    bool bom_{};
    std::optional<owned_index> owned_;

    document_view() = default;

    [[nodiscard]] std::size_t first_data() const noexcept {
        return table_.header && records_ != 0 ? 1 : 0;
    }

public:
    /** Transfer the index; rows and fields taken earlier stay valid.

        The storage and its memory resource move with the index, so no slot is
        copied. The source is left empty.
        @param other Document to transfer.
    */
    document_view(document_view&& other) noexcept
        : table_(other.table_),
          records_(other.records_),
          fields_(other.fields_),
          bom_(other.bom_),
          owned_(std::move(other.owned_)) {
        other.table_.rows = nullptr;
        other.table_.fields = nullptr;
        other.records_ = 0;
        other.fields_ = 0;
    }

    /** Transfer the index into this document; rows and fields taken from other stay valid.

        The storage and its memory resource move with the index, even when the
        two documents use different resources, so no slot is copied or
        reallocated. Rows taken from this document before the assignment
        become invalid. The source is left empty.
        @param other Document to transfer.
        @return This document.
    */
    document_view& operator=(document_view&& other) noexcept {
        if (this != &other) {
            std::destroy_at(this);
            std::construct_at(this, std::move(other));
        }
        return *this;
    }

    /** Release the index storage. */
    ~document_view() = default;

    /** A document is never copied implicitly. */
    document_view(document_view const&) = delete;
    /** A document is never copy-assigned. */
    document_view& operator=(document_view const&) = delete;

    /** The data records, the header excluded.
        @return A random access range of rows.
    */
    [[nodiscard]] row_range rows() const& noexcept {
        auto const first = first_data();
        return {table_, first, records_ - first};
    }

    /** A temporary document cannot lend its rows. */
    [[nodiscard]] row_range rows() const&& = delete;

    /** The table as one node, every record included, for generic navigation.
        @return A node of kind table.
    */
    [[nodiscard]] value_view root() const& noexcept {
        return {table_, node_kind::table, 0, records_, 0};
    }

    /** A temporary document cannot lend its root. */
    [[nodiscard]] value_view root() const&& = delete;

    /** Every record, the header included.
        @return A random access range of rows.
    */
    [[nodiscard]] row_range records() const& noexcept { return {table_, 0, records_}; }

    /** A temporary document cannot lend its records. */
    [[nodiscard]] row_range records() const&& = delete;

    /** The header record, when the dialect declares one.
        @return Record 0, or nothing without a header.
    */
    [[nodiscard]] std::optional<row_view> header() const& noexcept {
        if (!table_.header || records_ == 0) {
            return std::nullopt;
        }
        return records()[0];
    }

    /** A temporary document cannot lend its header. */
    [[nodiscard]] std::optional<row_view> header() const&& = delete;

    /** Find a column by its exact header name.
        @param name Unescaped name, compared as bytes.
        @return The first matching field index, or nothing without a header or match.
    */
    [[nodiscard]] std::optional<std::size_t> column(std::string_view name) const noexcept {
        if (!table_.header || records_ == 0) {
            return std::nullopt;
        }
        auto const h = records()[0];
        for (std::size_t i = 0; i < h.size(); ++i) {
            if (h[i].equals(name)) {
                return i;
            }
        }
        return std::nullopt;
    }

    /** Number of records, the header included.
        @return The count.
    */
    [[nodiscard]] std::size_t record_count() const noexcept { return records_; }

    /** Number of field slots of the index.
        @return The total over every record.
    */
    [[nodiscard]] std::size_t field_count() const noexcept { return fields_; }

    /** Whether the dialect declares a header.
        @return True for header_row::present.
    */
    [[nodiscard]] bool has_header() const noexcept { return table_.header; }

    /** Whether a byte order mark was stripped.
        @return True when the input started with one and the dialect strips it.
    */
    [[nodiscard]] bool has_bom() const noexcept { return bom_; }

    /** The whole input, byte order mark included.
        @return Borrowed input bytes.
    */
    [[nodiscard]] std::string_view encoded_bytes() const noexcept { return table_.source; }
};

namespace detail {

/** Shared builder for growable and caller-owned index storage. It is a
    consumer of the recognizer's events. */
struct index_builder {
    /** Caller storage for record descriptors. */
    std::span<row_record> fixed_rows;
    /** Caller storage for field descriptors. */
    std::span<field_record> fixed_fields;
    /** Whether to use only the supplied descriptor spans. */
    bool fixed{};

    /** Translate allocation failures raised by the supplied operation. */
    template <class F>
    static errc guarded(F&& f) noexcept {
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
        try {
#endif
            f();
            return errc::success;
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return errc::allocation_failure;
        } catch (std::length_error const&) {
            return errc::allocation_failure;
        }
#endif
    }

    /** The state of one build. */
    struct build_state {
        /** The document under construction. */
        document_view doc;
        /** The resource of growable storage. */
        std::pmr::memory_resource* resource{};
        /** Records indexed so far. */
        std::size_t rows{};
        /** Fields indexed so far. */
        std::size_t fields{};
    };

    /** The growable storage of a build, constructed with its first slot.
        @param b The build.
        @return The storage, from the build's resource.
    */
    static auto& owned(build_state& b) {
        if (!b.doc.owned_) {
            b.doc.owned_.emplace(b.resource);
        }
        return *b.doc.owned_;
    }

    /** Start the descriptor for a new record. */
    [[nodiscard]] errc add_row(build_state& b, event const& e) const {
        row_record* slot{};
        if (fixed) {
            if (b.rows == fixed_rows.size()) {
                return errc::workspace_exhausted;
            }
            slot = &fixed_rows[b.rows];
        } else {
            if (auto const code = guarded([&] { owned(b).rows.emplace_back(); });
                code != errc::success) {
                return code;
            }
            slot = &owned(b).rows.back();
        }
        index_access::open(*slot, static_cast<std::size_t>(e.offset), b.fields);
        ++b.rows;
        return errc::success;
    }

    /** Append the descriptor for a complete field. */
    [[nodiscard]] errc add_field(build_state& b, event const& e) const {
        field_record* slot{};
        if (fixed) {
            if (b.fields == fixed_fields.size()) {
                return errc::workspace_exhausted;
            }
            slot = &fixed_fields[b.fields];
        } else {
            if (auto const code = guarded([&] { owned(b).fields.emplace_back(); });
                code != errc::success) {
                return code;
            }
            slot = &owned(b).fields.back();
        }
        index_access::field(*slot, static_cast<std::size_t>(e.offset),
                            static_cast<std::size_t>(e.end), static_cast<std::size_t>(e.escapes));
        ++b.fields;
        return errc::success;
    }

    /** Record the final byte position, field count and line break. */
    void end_row(build_state& b, event const& e) const {
        auto& slot = fixed ? fixed_rows[b.rows - 1] : owned(b).rows.back();
        index_access::close(slot, static_cast<std::size_t>(e.end - length(e.terminator)),
                            static_cast<std::size_t>(e.field), e.terminator);
    }

    /** Publish the descriptor spans and counts in the document. */
    void finish(build_state& b) const {
        b.doc.records_ = b.rows;
        b.doc.fields_ = b.fields;
        if (fixed) {
            b.doc.table_.rows = fixed_rows.data();
            b.doc.table_.fields = fixed_fields.data();
        } else if (b.doc.owned_) {
            b.doc.table_.rows = b.doc.owned_->rows.data();
            b.doc.table_.fields = b.doc.owned_->fields.data();
        }
    }

    /** Apply one native event to the index under construction. */
    [[nodiscard]] errc consume(build_state& b, event const& e) const {
        switch (e.kind) {
            case event_kind::table_begin: b.doc.bom_ = e.bom; break;
            case event_kind::row_begin: return add_row(b, e);
            case event_kind::field_end: return add_field(b, e);
            case event_kind::row_end: end_row(b, e); break;
            case event_kind::field_part:
            case event_kind::table_end: break;
        }
        return errc::success;
    }

    /** Build a borrowed document over a complete input. */
    [[nodiscard]] result<document_view> build(std::string_view input, parse_options const& options,
                                              std::pmr::memory_resource* resource) const {
        build_state b{.doc = document_view(), .resource = resource};
        b.doc.table_.source = input;
        b.doc.table_.quote = options.dialect.quote;
        b.doc.table_.header = options.dialect.header == header_row::present;
        csv::detail::machine m(options, resource);
        std::size_t consumed = 0;
        for (;;) {
            auto const s =
                m.next(std::string_view(input.data() + consumed, input.size() - consumed), true);
            consumed += s.consumed;
            if (s.what == csv::detail::signal::error) {
                return m.failure();
            }
            if (s.what != csv::detail::signal::event) {
                return diagnostic{
                    .code = make_error_code(errc::invalid_state),
                    .where = m.location(),
                };
            }
            auto const& e = m.current();
            if (auto const code = consume(b, e); code != errc::success) {
                return diagnostic{
                    .code = make_error_code(code),
                    .where = {.offset = e.offset, .row = e.row, .field = e.field},
                };
            }
            if (e.kind == event_kind::table_end) {
                finish(b);
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
                if (b.doc.owned_) {
                    auto const code = guarded([&] {
                        // Moving the document into the result transfers two vectors.
                        csv::detail::probe_proxy(resource);
                        csv::detail::probe_proxy(resource);
                    });
                    if (code != errc::success) {
                        return diagnostic{
                            .code = make_error_code(code),
                            .where = {.offset = e.offset, .row = e.row, .field = e.field},
                        };
                    }
                }
#endif
                return std::move(b.doc);
            }
        }
    }
};

/** Deduction leaves an untyped {} to the parse_options overload. */
template <class P>
concept index_resource = (std::is_pointer_v<P> || std::is_null_pointer_v<P>) &&
                         std::convertible_to<P, std::pmr::memory_resource*>;

}  // namespace detail

/** Index one complete table, borrowing its immutable bytes.

    The index and the header names use the resource. Growth is geometric;
    for an exact storage budget use the overload with caller storage.
    @tparam R Stable input.
    @param input Whole table, kept alive and unchanged while the document and
    its rows are used.
    @param options Dialect and budgets.
    @param resource Resource kept alive through destruction of the document.
    @return The complete index, or a located diagnostic. A null resource is invalid_argument.
*/
template <stable_input R>
[[nodiscard]] result<document_view> parse_view(
    R&& input, parse_options const& options = parse_options(),
    std::pmr::memory_resource* resource = std::pmr::get_default_resource()) {
    if (!resource) {
        return diagnostic{.code = make_error_code(errc::invalid_argument), .where = {}};
    }
    return detail::index_builder{}.build(as_text(input), options, resource);
}

/** Index a table with default options and a borrowed resource.
    @tparam R Stable input.
    @tparam P Pointer convertible to a memory resource, or nullptr.
    @param input Whole table, kept alive and unchanged.
    @param resource Resource kept alive through destruction of the document.
    @return The index or a diagnostic; a null resource is invalid_argument.
*/
template <stable_input R, detail::index_resource P>
[[nodiscard]] result<document_view> parse_view(R&& input, P resource) {
    return parse_view(std::forward<R>(input), parse_options(), resource);
}

/** Index a table into caller storage, allocating no slot.

    A failed build may have written scratch slots but exposes no partial
    table. Header names, kept to check duplicates, use the resource; without
    a header nothing is allocated at all, so a resource that refuses every
    allocation, such as std::pmr::null_memory_resource(), serves.
    @tparam R Stable input.
    @param input Whole table, kept alive and unchanged.
    @param rows One slot per record, kept alive with the document.
    @param fields One slot per field, kept alive with the document.
    @param options Dialect and budgets.
    @param names Resource for the header names; it outlives the call.
    @return The index, workspace_exhausted when a span is too small, or another diagnostic.
*/
template <stable_input R>
[[nodiscard]] result<document_view> parse_view(
    R&& input, std::span<row_record> rows, std::span<field_record> fields,
    parse_options const& options = parse_options(),
    std::pmr::memory_resource* names = std::pmr::get_default_resource()) {
    if (!names) {
        return diagnostic{.code = make_error_code(errc::invalid_argument), .where = {}};
    }
    return detail::index_builder{.fixed_rows = rows, .fixed_fields = fields, .fixed = true}.build(
        as_text(input), options, names);
}

}  // namespace webcpp::data_formats::csv::views

namespace webcpp::data_formats::csv {
/** Expose the borrowing overloads of views::parse_view. */
using views::parse_view;
}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_VIEWS_INDEX_HPP
