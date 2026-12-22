// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_FRAGMENT_HPP
#define WEBCPP_DATA_FORMATS_CSV_FRAGMENT_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>

#include <boost/system/result.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace webcpp::data_formats::csv {

/** An RFC 7111 fragment identifier: a selection of rows, columns or cells.

    Rows are records, the header included, and rows and columns count from
    one. `*` is the last row or column. Each spec is evaluated on its own
    against the size of the table: a single position beyond the size, a
    position zero, or an inverse range (after resolving `*`) selects
    nothing, and a range beyond the size is clipped. The selection is the
    union of the specs. A fragment that breaks the grammar is
    invalid_fragment; RFC 7111 then asks the application to ignore it.
    Numbers too large for 64 bits saturate, which is beyond any table.
*/
class fragment {
public:
    /** The selector of a fragment. */
    enum class selector : std::uint8_t {
        /** `row=`: whole records. */
        row,
        /** `col=`: whole columns. */
        col,
        /** `cell=`: rectangles of fields. */
        cell,
    };

    /** A position: a number from one, or `*` for the last. */
    struct position {
        /** The number, ignored for `*`. */
        std::uint64_t number{};
        /** Whether the position is `*`. */
        bool last{};
    };

    /** One spec: a single position or a range, of rows, columns or cells.

        For row and col specs only the row (or column) members are used: a
        row spec keeps its range in `first_row` and `last_row`, a col spec in
        `first_col` and `last_col`.
    */
    struct spec {
        /** First row of the range. */
        position first_row{};
        /** First column of the range. */
        position first_col{};
        /** Last row of the range, equal to the first for a single position. */
        position last_row{};
        /** Last column of the range, equal to the first for a single position. */
        position last_col{};
    };

private:
    selector selector_{};
    std::vector<spec> specs_;

    static constexpr std::uint64_t saturated = ~std::uint64_t{0};

    static bool parse_position(std::string_view& s, position& out) noexcept {
        if (s.starts_with('*')) {
            out = {.number = 0, .last = true};
            s.remove_prefix(1);
            return true;
        }
        std::size_t n = 0;
        std::uint64_t value = 0;
        while (n < s.size() && s[n] >= '0' && s[n] <= '9') {
            auto const digit = static_cast<std::uint64_t>(s[n] - '0');
            value = value > (saturated - digit) / 10 ? saturated : (value * 10) + digit;
            ++n;
        }
        if (n == 0) {
            return false;
        }
        out = {.number = value, .last = false};
        s.remove_prefix(n);
        return true;
    }

    // A position, then optionally "-" and a second position.
    static bool parse_range(std::string_view& s, position& first, position& last) noexcept {
        if (!parse_position(s, first)) {
            return false;
        }
        last = first;
        if (!s.starts_with('-')) {
            return true;
        }
        s.remove_prefix(1);
        return parse_position(s, last);
    }

    // A row position, a comma and a column position.
    static bool parse_cell(std::string_view& s, position& row, position& col) noexcept {
        if (!parse_position(s, row) || !s.starts_with(',')) {
            return false;
        }
        s.remove_prefix(1);
        return parse_position(s, col);
    }

    static bool parse_spec(selector which, std::string_view& s, spec& out) noexcept {
        switch (which) {
            case selector::row: return parse_range(s, out.first_row, out.last_row);
            case selector::col: return parse_range(s, out.first_col, out.last_col);
            case selector::cell: break;
        }
        if (!parse_cell(s, out.first_row, out.first_col)) {
            return false;
        }
        out.last_row = out.first_row;
        out.last_col = out.first_col;
        if (!s.starts_with('-')) {
            return true;
        }
        s.remove_prefix(1);
        return parse_cell(s, out.last_row, out.last_col);
    }

    // Resolve a position to a number from one; zero means none.
    static std::uint64_t resolve(position p, std::uint64_t size) noexcept {
        return p.last ? size : p.number;
    }

    // Whether index i (from one) lies in [first, last] under the rules of RFC 7111:
    // a zero position, an inverse range or a start beyond the size selects
    // nothing, and the end is clipped to the size.
    static bool within(position first, position last, std::uint64_t i,
                       std::uint64_t size) noexcept {
        auto const a = resolve(first, size);
        auto const b = resolve(last, size);
        if (a == 0 || a > b || a > size) {
            return false;
        }
        return i >= a && i <= (b < size ? b : size);
    }

public:
    /** Parse a fragment identifier.
        @param text The fragment without the leading `#`, for example `row=2-4;7`.
        @return The fragment, or invalid_fragment for a syntax error.
    */
    [[nodiscard]] static boost::system::result<fragment> parse(std::string_view text) {
        fragment f;
        if (text.starts_with("row=")) {
            f.selector_ = selector::row;
        } else if (text.starts_with("col=")) {
            f.selector_ = selector::col;
        } else if (text.starts_with("cell=")) {
            f.selector_ = selector::cell;
        } else {
            return make_error_code(errc::invalid_fragment);
        }
        text.remove_prefix(text.find('=') + 1);
        for (;;) {
            spec s{};
            if (!parse_spec(f.selector_, text, s)) {
                return make_error_code(errc::invalid_fragment);
            }
            f.specs_.push_back(s);
            if (text.empty()) {
                return f;
            }
            if (!text.starts_with(';')) {
                return make_error_code(errc::invalid_fragment);
            }
            text.remove_prefix(1);
        }
    }

    /** The selector.
        @return row, col or cell.
    */
    [[nodiscard]] selector which() const noexcept { return selector_; }

    /** The specs in their order.
        @return One spec at least.
    */
    [[nodiscard]] std::span<spec const> specs() const noexcept { return specs_; }

    /** Whether a field is selected.
        @param row Row of the field, from one; the header is row one.
        @param col Column of the field, from one.
        @param rows Number of records of the table, the header included.
        @param cols Number of fields of the field's record.
        @return True when any spec selects the field.
    */
    [[nodiscard]] bool selects(std::uint64_t row, std::uint64_t col, std::uint64_t rows,
                               std::uint64_t cols) const noexcept {
        if (row == 0 || col == 0 || row > rows || col > cols) {
            return false;
        }
        return std::ranges::any_of(specs_, [&](spec const& s) {
            bool const rows_ok =
                selector_ == selector::col || within(s.first_row, s.last_row, row, rows);
            bool const cols_ok =
                selector_ == selector::row || within(s.first_col, s.last_col, col, cols);
            return rows_ok && cols_ok;
        });
    }
};

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_FRAGMENT_HPP
