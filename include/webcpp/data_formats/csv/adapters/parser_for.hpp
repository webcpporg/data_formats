// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ADAPTERS_PARSER_FOR_HPP
#define WEBCPP_DATA_FORMATS_CSV_ADAPTERS_PARSER_FOR_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/adapters/binding.hpp>
#include <webcpp/data_formats/csv/adapters/options.hpp>
#include <webcpp/data_formats/csv/basic_parser.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/source.hpp>

#include <webcpp/wire/destination.hpp>
#include <webcpp/wire/project.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/system/error_code.hpp>

#include <algorithm>
#include <array>
#include <bitset>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace webcpp::data_formats::csv::adapters::detail {

/** The resolved column names of a flat record, in declaration order.
    @tparam R Flat record.
*/
template <flat_record R>
struct columns_of {
    /** The shared layout. */
    using schema = wire::record_schema<R, wire_binding>;
    /** Number of columns. */
    static constexpr std::size_t count = schema::count;
    /** Longest resolved name, the bound of a header name worth matching. */
    static constexpr std::size_t longest = [] {
        std::size_t n = 0;
        for (auto const name : schema::declared) {
            n = (std::max)(n, name.size());
        }
        return n;
    }();
};

/** Read one field or fragment into its selected destination.

    A complete field borrows the input. Only fragmented numbers and
    booleans need a contiguous copy before conversion.
    @tparam M The selected leaf type.
    @param e A field fragment or the final part of the field.
    @param first True on the first part, including an unsplit field.
    @param booleans Spellings for Boolean values.
    @param scratch Storage for a split number or Boolean.
    @param out Destination for this field.
    @return The first conversion failure, or success.
*/
template <leaf_type M>
errc read_field(event const& e, bool first, bool_text const& booleans, std::string& scratch,
                M& out) {
    if constexpr (std::same_as<M, std::string>) {
        if (first) {
            out.assign(e.data);
        } else {
            out.append(e.data);
        }
        return errc::success;
    } else {
        if (first && e.kind == event_kind::field_end) {
            return read_text(e.data, booleans, out);
        }
        scratch.append(e.data);
        if (e.kind == event_kind::field_part) {
            return errc::success;
        }
        auto const result = read_text(scratch, booleans, out);
        scratch.clear();
        return result;
    }
}

/** Drive a table of records, or one record, from native events.

    Resolve the header against the Wire schema once and visit the selected
    member directly for each field. Without a header, use declaration order.
    The header is checked once it ends: a column without a member
    is unknown_field unless ignored, two columns of one member are
    duplicate_key, a member without a column is missing_field. Text fields
    stream as fragments; any other leaf collects its pieces, bounded by the
    field budget, and converts the complete text. Incremental input publishes
    only complete records and assigns a single record at the end of the
    table. Direct input can update existing fields as they arrive.
    @tparam T Table destination of records.
    @tparam Reuse Allow writes to existing records.
    @tparam Rows False for record shapes; row tables have their own handler.
*/
template <table_destination T, bool Reuse = false, bool Rows = shape_of<T> == shape::rows>
class into_handler {
    using binding = wire_binding;
    static constexpr shape kind = shape_of<T>;
    using record = record_type<T>::type;
    using columns = columns_of<record>;
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    using storage =
        std::conditional_t<kind == shape::record, std::conditional_t<Reuse, std::monostate, T>,
                           wire::sequence_input<T, binding, Reuse>>;

    T* out_;
    read_options options_;
    storage rows_{};
    std::size_t required_{};
    bool done_{};
    std::vector<std::size_t> columns_;
    std::array<char, columns::longest + 1> name_{};
    std::size_t name_size_{};
    std::string scratch_;
    std::uint64_t records_{};
    std::size_t column_{};
    std::size_t member_{};
    bool by_name_{};
    bool header_row_{};
    bool header_seen_{};
    bool field_open_{};

    static bool fail(boost::system::error_code& ec, errc why) {
        ec = make_error_code(why);
        return false;
    }

    record& current() {
        if constexpr (kind != shape::record) {
            return rows_.current(*out_);
        } else if constexpr (Reuse) {
            return *out_;
        } else {
            return rows_;
        }
    }

    // Keep the bounded prefix of a header name; longer names match no member.
    // name_size_ saturates at the buffer size, one past the longest member
    // name, so it never indexes past the buffer and never wraps.
    void name_piece(std::string_view piece) noexcept {
        auto const n = (std::min)(name_.size() - name_size_, piece.size());
        if (n != 0) {
            std::ranges::copy_n(piece.begin(), static_cast<std::ptrdiff_t>(n),
                                name_.begin() + static_cast<std::ptrdiff_t>(name_size_));
        }
        name_size_ = piece.size() > n ? name_.size() : name_size_ + n;
    }

    [[nodiscard]] std::size_t resolve_name() const noexcept {
        if (name_size_ > columns::longest) {
            return npos;
        }
        auto const found = columns::schema::find(std::string_view(name_.data(), name_size_));
        return found == columns::schema::npos ? npos : found;
    }

    bool header_field(event const& e) {
        name_piece(e.data);
        if (e.kind == event_kind::field_end) {
            columns_.push_back(resolve_name());
            name_size_ = 0;
        }
        return true;
    }

    bool check_header(boost::system::error_code& ec) {
        std::bitset<columns::count> seen;
        // Trailing ignored columns can be absent in a ragged row.
        required_ = 0;
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            auto const m = columns_[i];
            if (m == npos) {
                if (options_.unknown_columns == wire::unknown_keys::reject) {
                    return fail(ec, errc::unknown_field);
                }
                continue;
            }
            if (seen.test(m)) {
                return fail(ec, errc::duplicate_key);
            }
            seen.set(m);
            required_ = i + 1;
        }
        return seen.count() == columns::count || fail(ec, errc::missing_field);
    }

    bool record_field(event const& e, boost::system::error_code& ec) {
        bool const first = !field_open_;
        if (first) {
            field_open_ = true;
            if (by_name_) {
                member_ = column_ < columns_.size() ? columns_[column_] : npos;
            } else {
                member_ = column_ < columns::count ? column_ : npos;
            }
        }
        if (member_ == npos) {
            return options_.unknown_columns != wire::unknown_keys::reject ||
                   fail(ec, errc::unknown_field);
        }
        auto const result = columns::schema::visit(current(), member_, [&](auto& target) {
            return read_field(e, first, options_.booleans, scratch_, target);
        });
        return result == errc::success || fail(ec, result);
    }

    bool begin_table(boost::system::error_code& ec) {
        if (auto const v = csv::detail::validate(options_.booleans); v != errc::success) {
            return fail(ec, v);
        }
        done_ = false;
        required_ = columns::count;
        if constexpr (kind != shape::record) {
            rows_.begin(*out_);
        } else if constexpr (!Reuse) {
            rows_ = T{};
        }
        records_ = 0;
        columns_.clear();
        scratch_.clear();
        name_size_ = 0;
        header_row_ = false;
        header_seen_ = false;
        field_open_ = false;
        return true;
    }

    bool begin_row(event const& e, boost::system::error_code& ec) {
        column_ = 0;
        field_open_ = false;
        // The parser's dialect marks the header; the mapping options must expect it.
        if (e.header != (by_name_ && !header_seen_)) {
            return fail(ec, errc::invalid_argument);
        }
        if (e.header) {
            header_seen_ = true;
            header_row_ = true;
            columns_.clear();
            return true;
        }
        // A one-record destination takes a single data record. The shape is a constant, which
        // a plain if would test at run time (MSVC's C4127).
        if constexpr (kind == shape::record) {
            if (records_ != 0) {
                return fail(ec, errc::record_count_mismatch);
            }
        }
        return true;
    }

    bool field(event const& e, boost::system::error_code& ec) {
        bool const ok = header_row_ ? header_field(e) : record_field(e, ec);
        if (ok && e.kind == event_kind::field_end) {
            ++column_;
            field_open_ = false;
        }
        return ok;
    }

    bool end_row(boost::system::error_code& ec) {
        if (header_row_) {
            header_row_ = false;
            return check_header(ec);
        }
        // A checked header maps each member exactly once. Only a short
        // row can omit a required member.
        if (column_ < required_) {
            return fail(ec, errc::missing_field);
        }
        ++records_;
        if constexpr (kind == shape::record) {
            return true;
        } else {
            return rows_.publish(*out_, ec);
        }
    }

    bool end_table(boost::system::error_code& ec) {
        // Mapping by name needs a header, which only a parser without one omits.
        if (by_name_ && !header_seen_) {
            return fail(ec, errc::invalid_argument);
        }
        if constexpr (kind == shape::record) {
            if (records_ != 1) {
                return fail(ec, errc::record_count_mismatch);
            }
            if constexpr (!Reuse) {
                *out_ = std::move(rows_);
            }
        } else {
            rows_.finish(*out_);
        }
        done_ = true;
        return true;
    }

public:
    /** Borrow the destination across parser resets.
        @param out Destination kept alive and disjoint from the input.
        @param options Mapping options; the dialect must equal the parser's. A
        parser that disagrees about the header fails with invalid_argument.
    */
    into_handler(T* out, read_options const& options)
        : out_(out),
          options_(options),
          by_name_(options.parsing.dialect.header == header_row::present) {}

    /** Map one native event.
        @param e Native event.
        @param ec Set on failure.
        @return False on failure.
    */
    bool on_event(event const& e, boost::system::error_code& ec) {
        switch (e.kind) {
            case event_kind::table_begin: return begin_table(ec);
            case event_kind::row_begin: return begin_row(e, ec);
            case event_kind::field_part:
            case event_kind::field_end: return field(e, ec);
            case event_kind::row_end: return end_row(ec);
            case event_kind::table_end: return end_table(ec);
        }
        return true;
    }

    /** Whether the destination received a complete table.
        @return True after a successful end of table.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }
};

/** Fill a row table from native events, with the shared Wire destination rules.

    Every record, the header included, is one row: a sequence of fields
    converted with the leaf grammars. The incremental parser clears the
    destination when the table starts and publishes complete rows. Direct
    input can update existing vector rows and cells in place. A failure can
    leave an unfinished row and an old suffix. Text fields stream into
    their element; other leaves collect pieces within the field budget.
    @tparam T Row table destination.
    @tparam Reuse Allow writes to existing rows and cells.
*/
template <table_destination T, bool Reuse>
class into_handler<T, Reuse, true> {
    using binding = wire_binding;
    using row_type = std::ranges::range_value_t<T const>;

    T* out_;
    read_options options_;
    wire::sequence_input<T, binding, Reuse> rows_;
    wire::sequence_input<row_type, binding, Reuse> cells_;
    std::string scratch_;
    bool done_{};

    static bool fail(boost::system::error_code& ec, errc why) {
        ec = make_error_code(why);
        return false;
    }

    bool field(event const& e, boost::system::error_code& ec) {
        auto& row = rows_.current(*out_);
        bool const first = !cells_.active();
        auto const result = read_field(e, first, options_.booleans, scratch_, cells_.current(row));
        if (result != errc::success) {
            return fail(ec, result);
        }
        if (e.kind == event_kind::field_part) {
            return true;
        }
        return cells_.publish(row, ec);
    }

public:
    /** Borrow the destination across parser resets.
        @param out Destination kept alive and disjoint from the input.
        @param options Mapping options; the dialect must equal the parser's.
    */
    into_handler(T* out, read_options const& options) : out_(out), options_(options) {}

    /** Fill the destination from one native event.
        @param e Native event.
        @param ec Set on failure.
        @return False on failure.
    */
    bool on_event(event const& e, boost::system::error_code& ec) {
        switch (e.kind) {
            case event_kind::table_begin:
                if (auto const v = csv::detail::validate(options_.booleans); v != errc::success) {
                    return fail(ec, v);
                }
                done_ = false;
                scratch_.clear();
                rows_.begin(*out_);
                return true;
            case event_kind::row_begin: cells_.begin(rows_.current(*out_)); return true;
            case event_kind::field_part:
            case event_kind::field_end: return field(e, ec);
            case event_kind::row_end:
                cells_.finish(rows_.current(*out_));
                return rows_.publish(*out_, ec);
            case event_kind::table_end:
                rows_.finish(*out_);
                done_ = true;
                return true;
        }
        return true;
    }

    /** Whether the destination received a complete table.
        @return True after a successful end of table.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }
};

/** The text of a contiguous input of bytes: a string literal loses its final zero.
    @tparam R Contiguous sized range of one-byte elements.
    @param input Input.
    @return The same storage as characters.
*/
template <class R>
    requires std::ranges::contiguous_range<R const> && std::ranges::sized_range<R const> &&
             byte_like<std::remove_cv_t<std::ranges::range_value_t<R const>>>
[[nodiscard]] std::string_view input_text(R const& input) noexcept {
    auto const size = static_cast<std::size_t>(std::ranges::size(input));
    auto const* data = reinterpret_cast<char const*>(std::ranges::data(input));
    constexpr bool literal =
        std::is_array_v<R> && std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, char>;
    bool const terminated = literal && size != 0 && data[size - 1] == '\0';
    return {data, terminated ? size - 1 : size};
}

/** A contiguous input of bytes: a string, a string literal, a span of bytes.
    @tparam R Candidate.
*/
template <class R>
concept byte_input = std::ranges::contiguous_range<R const> && std::ranges::sized_range<R const> &&
                     byte_like<std::remove_cv_t<std::ranges::range_value_t<R const>>>;

}  // namespace webcpp::data_formats::csv::adapters::detail

namespace webcpp::data_formats::csv {

/** An incremental parser that fills a typed destination, one table per reset.

    Construct it with the read options, a pointer to the destination and the
    same read options again: `parser_for<T> p(o.parsing, &out, o)`. A
    parser whose dialect disagrees with the mapping options about the header
    fails with invalid_argument at the first record, or at the end of a
    table without records. Each write may be any chunk; the table ends with
    the last write. A sequence destination is cleared when the table starts
    and receives each record once it is complete, so a failure can leave a
    prefix of complete records. location() tells where a failure was
    detected: a field that does not convert is located at its raw slice.
    @tparam T Table destination.
*/
template <table_destination T>
using parser_for = basic_parser<adapters::detail::into_handler<T>>;

namespace adapters::detail {

/** Read exactly one root into the destination supplied by Codecs. */
template <table_destination T, adapters::detail::byte_input R>
void read_complete(T& out, R const& input, boost::system::error_code& ec,
                   read_options const& options = {}) {
    basic_parser<into_handler<T, true>> p(options.parsing, std::addressof(out), options);
    auto const text = adapters::detail::input_text(input);
    static_cast<void>(p.write_some(false, text.data(), text.size(), ec));
    if (!ec && !p.done()) {
        ec = make_error_code(errc::invalid_state);
    }
}

}  // namespace adapters::detail

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_ADAPTERS_PARSER_FOR_HPP
