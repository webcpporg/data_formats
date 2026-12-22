// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_VIEWS_ROW_HPP
#define WEBCPP_DATA_FORMATS_CSV_VIEWS_ROW_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/views/field.hpp>

#include <boost/system/result.hpp>

#include <compare>
#include <cstddef>
#include <iterator>
#include <optional>
#include <ranges>
#include <string_view>

namespace webcpp::data_formats::csv::views {

namespace detail {
struct index_access;
}  // namespace detail

/** Caller storage for one record of an index. */
class row_record {
    friend struct detail::index_access;
    std::size_t begin_{};
    std::size_t end_{};
    std::size_t first_{};
    std::size_t count_{};
    csv::terminator terminator_{};

public:
    /** An unused slot. */
    row_record() = default;
};

/** Caller storage for one field of an index. */
class field_record {
    friend struct detail::index_access;
    std::size_t begin_{};
    std::size_t end_{};
    std::size_t escapes_{};

public:
    /** An unused slot. */
    field_record() = default;
};

namespace detail {

/** What every row handle needs: the input, the record tables and the quote. */
struct table_ref {
    /** The whole input. */
    std::string_view source{};
    /** First record of the table. */
    row_record const* rows{};
    /** First field of the table. */
    field_record const* fields{};
    /** Quote character of the dialect. */
    char quote = '"';
    /** Whether record 0 is the header. */
    bool header{};
};

/** Read and write access to index slots for the library's own builder. */
struct index_access {
    /** Fill a record slot when its row begins. */
    static void open(row_record& r, std::size_t begin, std::size_t first) noexcept {
        r.begin_ = begin;
        r.end_ = begin;
        r.first_ = first;
        r.count_ = 0;
        r.terminator_ = csv::terminator::none;
    }

    /** Complete a record slot when its row ends. */
    static void close(row_record& r, std::size_t end, std::size_t count,
                      csv::terminator t) noexcept {
        r.end_ = end;
        r.count_ = count;
        r.terminator_ = t;
    }

    /** Fill a field slot. */
    static void field(field_record& f, std::size_t begin, std::size_t end,
                      std::size_t escapes) noexcept {
        f.begin_ = begin;
        f.end_ = end;
        f.escapes_ = escapes;
    }

    /** The view of a field slot. */
    static field_view view(table_ref const& t, field_record const& f) noexcept {
        return field_access::make(std::string_view(t.source.data() + f.begin_, f.end_ - f.begin_),
                                  f.begin_, f.escapes_, t.quote);
    }

    /** Raw begin of a record. */
    static std::size_t begin(row_record const& r) noexcept { return r.begin_; }

    /** Raw end of a record, without its line break. */
    static std::size_t end(row_record const& r) noexcept { return r.end_; }

    /** First field index of a record. */
    static std::size_t first(row_record const& r) noexcept { return r.first_; }

    /** Field count of a record. */
    static std::size_t count(row_record const& r) noexcept { return r.count_; }

    /** Line break of a record. */
    static csv::terminator terminator(row_record const& r) noexcept { return r.terminator_; }
};

}  // namespace detail

/** One record of an indexed table.

    A row borrows the input and the index storage, which must stay alive and
    unchanged; it does not refer to the document object, so moving the
    document keeps it valid. Fields are random access.
*/
class row_view {
    friend class row_range;
    detail::table_ref table_{};
    std::size_t index_{};

    row_view(detail::table_ref const& t, std::size_t index) noexcept : table_(t), index_(index) {}

    [[nodiscard]] row_record const& record() const noexcept { return table_.rows[index_]; }

public:
    /** Random access over the fields of a row. */
    class iterator {
        detail::table_ref table_{};
        field_record const* at_{};

    public:
        /** Element type. */
        using value_type = field_view;
        /** Distance type. */
        using difference_type = std::ptrdiff_t;
        /** Iterator concept. */
        using iterator_concept = std::random_access_iterator_tag;
        /** Legacy category: elements are values, not references. */
        using iterator_category = std::input_iterator_tag;

        /** A singular iterator. */
        iterator() = default;

        /** An iterator at a field slot.
            @param t Table of the row.
            @param at Field slot.
        */
        iterator(detail::table_ref const& t, field_record const* at) noexcept
            : table_(t), at_(at) {}

        /** The field.
            @return A view borrowing the input.
        */
        field_view operator*() const noexcept { return detail::index_access::view(table_, *at_); }

        /** A field at an offset.
            @param n Distance from this position.
            @return A view borrowing the input.
        */
        field_view operator[](difference_type n) const noexcept { return *(*this + n); }

        /** Next field.
            @return This iterator.
        */
        iterator& operator++() noexcept {
            ++at_;
            return *this;
        }

        /** Next field.
            @return The previous position.
        */
        iterator operator++(int) noexcept {
            auto c = *this;
            ++at_;
            return c;
        }

        /** Previous field.
            @return This iterator.
        */
        iterator& operator--() noexcept {
            --at_;
            return *this;
        }

        /** Previous field.
            @return The previous position.
        */
        iterator operator--(int) noexcept {
            auto c = *this;
            --at_;
            return c;
        }

        /** Move forward.
            @param n Distance.
            @return This iterator.
        */
        // lint-std: std::random_access_iterator, whose i += n returns i
        iterator& operator+=(difference_type n) noexcept {
            at_ += n;
            return *this;
        }

        /** Move backward.
            @param n Distance.
            @return This iterator.
        */
        // lint-std: std::random_access_iterator, whose i -= n returns i
        iterator& operator-=(difference_type n) noexcept {
            at_ -= n;
            return *this;
        }

        /** Offset an iterator.
            @param i Iterator to move.
            @param n Signed displacement.
            @return The moved copy.
        */
        friend iterator operator+(iterator i, difference_type n) noexcept { return i += n; }

        /** Offset an iterator.
            @param n Signed displacement.
            @param i Iterator to move.
            @return The moved copy.
        */
        friend iterator operator+(difference_type n, iterator i) noexcept { return i += n; }

        /** Offset an iterator backward.
            @param i Iterator to move.
            @param n Signed displacement.
            @return The moved copy.
        */
        friend iterator operator-(iterator i, difference_type n) noexcept { return i -= n; }

        /** Distance between positions.
            @param a First iterator.
            @param b Second iterator.
            @return The signed distance.
        */
        friend difference_type operator-(iterator const& a, iterator const& b) noexcept {
            return a.at_ - b.at_;
        }

        /** Compare positions.
            @param a First iterator.
            @param b Second iterator.
            @return True for the same slot.
        */
        friend bool operator==(iterator const& a, iterator const& b) noexcept {
            return a.at_ == b.at_;
        }

        /** Order positions.
            @param a First iterator.
            @param b Second iterator.
            @return The order of the slots.
        */
        friend std::strong_ordering operator<=>(iterator const& a, iterator const& b) noexcept {
            return a.at_ <=> b.at_;
        }
    };

    /** A singular row; only assignment is valid. */
    row_view() = default;

    /** Zero-based record index in the table, the header included.
        @return The index.
    */
    [[nodiscard]] std::size_t index() const noexcept { return index_; }

    /** Whether this record is the header.
        @return True for record 0 of a table read with a header.
    */
    [[nodiscard]] bool is_header() const noexcept { return table_.header && index_ == 0; }

    /** The header record of the row's table.
        @return Record 0 when the table was read with a header, otherwise nothing.
    */
    [[nodiscard]] std::optional<row_view> header() const noexcept {
        if (!table_.header) {
            return std::nullopt;
        }
        return row_view(table_, 0);
    }

    /** Number of fields, one at least.
        @return The count.
    */
    [[nodiscard]] std::size_t size() const noexcept {
        return detail::index_access::count(record());
    }

    /** A field without a range check.
        @param i Index below size().
        @return A view borrowing the input.
    */
    [[nodiscard]] field_view operator[](std::size_t i) const noexcept {
        return detail::index_access::view(table_,
                                          table_.fields[detail::index_access::first(record()) + i]);
    }

    /** A field with a range check.
        @param i Field index.
        @return The field, or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<field_view> at(std::size_t i) const noexcept {
        if (i >= size()) {
            return make_error_code(errc::index_out_of_range);
        }
        return (*this)[i];
    }

    /** The first field.
        @return An iterator.
    */
    [[nodiscard]] iterator begin() const noexcept {
        return {table_, table_.fields + detail::index_access::first(record())};
    }

    /** Past the last field.
        @return An iterator.
    */
    [[nodiscard]] iterator end() const noexcept {
        return begin() + static_cast<std::ptrdiff_t>(size());
    }

    /** Absolute offset of the first byte of the record.
        @return The offset.
    */
    [[nodiscard]] std::size_t offset() const noexcept {
        return detail::index_access::begin(record());
    }

    /** The raw record without its line break.
        @return Borrowed input bytes.
    */
    [[nodiscard]] std::string_view encoded_bytes() const noexcept {
        auto const b = detail::index_access::begin(record());
        return {table_.source.data() + b, detail::index_access::end(record()) - b};
    }

    /** The line break that ended the record.
        @return none for a last record without one.
    */
    [[nodiscard]] csv::terminator terminator() const noexcept {
        return detail::index_access::terminator(record());
    }

    /** The raw record with its line break.
        @return Borrowed input bytes.
    */
    [[nodiscard]] std::string_view terminated_bytes() const noexcept {
        auto const b = detail::index_access::begin(record());
        auto const e =
            detail::index_access::end(record()) + static_cast<std::size_t>(length(terminator()));
        return {table_.source.data() + b, e - b};
    }
};

/** A random access range of records of an indexed table.

    It borrows the input and the index storage, never the document object.
*/
class row_range {
    detail::table_ref table_{};
    std::size_t first_{};
    std::size_t count_{};

public:
    /** Random access over records. */
    class iterator {
        detail::table_ref table_{};
        std::size_t at_{};

    public:
        /** Element type. */
        using value_type = row_view;
        /** Distance type. */
        using difference_type = std::ptrdiff_t;
        /** Iterator concept. */
        using iterator_concept = std::random_access_iterator_tag;
        /** Legacy category: elements are values, not references. */
        using iterator_category = std::input_iterator_tag;

        /** A singular iterator. */
        iterator() = default;

        /** An iterator at a record.
            @param t Table.
            @param at Record index.
        */
        iterator(detail::table_ref const& t, std::size_t at) noexcept : table_(t), at_(at) {}

        /** The record.
            @return A row view.
        */
        row_view operator*() const noexcept { return {table_, at_}; }

        /** A record at an offset.
            @param n Distance.
            @return A row view.
        */
        row_view operator[](difference_type n) const noexcept { return *(*this + n); }

        /** Next record.
            @return This iterator.
        */
        iterator& operator++() noexcept {
            ++at_;
            return *this;
        }

        /** Next record.
            @return The previous position.
        */
        iterator operator++(int) noexcept {
            auto c = *this;
            ++at_;
            return c;
        }

        /** Previous record.
            @return This iterator.
        */
        iterator& operator--() noexcept {
            --at_;
            return *this;
        }

        /** Previous record.
            @return The previous position.
        */
        iterator operator--(int) noexcept {
            auto c = *this;
            --at_;
            return c;
        }

        /** Move forward.
            @param n Distance.
            @return This iterator.
        */
        // lint-std: std::random_access_iterator, whose i += n returns i
        iterator& operator+=(difference_type n) noexcept {
            at_ = static_cast<std::size_t>(static_cast<difference_type>(at_) + n);
            return *this;
        }

        /** Move backward.
            @param n Distance.
            @return This iterator.
        */
        iterator& operator-=(difference_type n) noexcept { return *this += -n; }

        /** Offset an iterator.
            @param i Iterator to move.
            @param n Signed displacement.
            @return The moved copy.
        */
        friend iterator operator+(iterator i, difference_type n) noexcept { return i += n; }

        /** Offset an iterator.
            @param n Signed displacement.
            @param i Iterator to move.
            @return The moved copy.
        */
        friend iterator operator+(difference_type n, iterator i) noexcept { return i += n; }

        /** Offset an iterator backward.
            @param i Iterator to move.
            @param n Signed displacement.
            @return The moved copy.
        */
        friend iterator operator-(iterator i, difference_type n) noexcept { return i -= n; }

        /** Distance between positions.
            @param a First iterator.
            @param b Second iterator.
            @return The signed distance.
        */
        friend difference_type operator-(iterator const& a, iterator const& b) noexcept {
            return static_cast<difference_type>(a.at_) - static_cast<difference_type>(b.at_);
        }

        /** Compare positions.
            @param a First iterator.
            @param b Second iterator.
            @return True for the same record.
        */
        friend bool operator==(iterator const& a, iterator const& b) noexcept {
            return a.at_ == b.at_;
        }

        /** Order positions.
            @param a First iterator.
            @param b Second iterator.
            @return The order of the records.
        */
        friend std::strong_ordering operator<=>(iterator const& a, iterator const& b) noexcept {
            return a.at_ <=> b.at_;
        }
    };

    /** An empty range. */
    row_range() = default;

    /** Records [first, first + count) of a table.
        @param t Table.
        @param first First record index.
        @param count Number of records.
    */
    row_range(detail::table_ref const& t, std::size_t first, std::size_t count) noexcept
        : table_(t), first_(first), count_(count) {}

    /** The first record.
        @return An iterator.
    */
    [[nodiscard]] iterator begin() const noexcept { return {table_, first_}; }

    /** Past the last record.
        @return An iterator.
    */
    [[nodiscard]] iterator end() const noexcept { return {table_, first_ + count_}; }

    /** Number of records.
        @return The count.
    */
    [[nodiscard]] std::size_t size() const noexcept { return count_; }

    /** Whether the range is empty.
        @return True without records.
    */
    [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

    /** A record without a range check.
        @param i Position below size().
        @return The row.
    */
    [[nodiscard]] row_view operator[](std::size_t i) const noexcept { return {table_, first_ + i}; }

    /** A record with a range check.
        @param i Position.
        @return The row, or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<row_view> at(std::size_t i) const noexcept {
        if (i >= count_) {
            return make_error_code(errc::index_out_of_range);
        }
        return (*this)[i];
    }
};

}  // namespace webcpp::data_formats::csv::views

/** A row's field range borrows the index, not the row object. */
template <>
inline constexpr bool
    std::ranges::enable_borrowed_range<webcpp::data_formats::csv::views::row_view> = true;

/** A record range borrows the index, not the range object. */
template <>
inline constexpr bool
    std::ranges::enable_borrowed_range<webcpp::data_formats::csv::views::row_range> = true;

#endif  // WEBCPP_DATA_FORMATS_CSV_VIEWS_ROW_HPP
