// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_VIEWS_FIELD_HPP
#define WEBCPP_DATA_FORMATS_CSV_VIEWS_FIELD_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/detail/number.hpp>
#include <webcpp/data_formats/csv/error.hpp>

#include <boost/system/result.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace webcpp::data_formats::csv::views {

class field_view;

namespace detail {
struct field_access;
}  // namespace detail

/** The pieces of an unescaped value, in order, borrowed from the input.

    A doubled quote ends a piece and the next piece starts with its second
    quote: `c""d` gives `c` and `"d`, the same pieces a recognizer yields for
    the whole input. An empty value has no piece.
*/
class chunk_range {
    std::string_view content_;
    char quote_{};

public:
    /** Iterates the pieces. */
    class iterator {
        std::string_view chunk_;
        std::string_view rest_;
        char quote_{};
        bool end_ = true;

        void take(std::size_t skip) noexcept {
            auto const cut = rest_.find(quote_, skip);
            if (cut == std::string_view::npos) {
                chunk_ = rest_;
                rest_ = {};
            } else {
                chunk_ = rest_;
                chunk_.remove_suffix(rest_.size() - cut);
                rest_.remove_prefix(cut + 1);
            }
        }

    public:
        /** Element type. */
        using value_type = std::string_view;
        /** Distance type. */
        using difference_type = std::ptrdiff_t;
        /** Iterator concept. */
        using iterator_concept = std::forward_iterator_tag;
        /** Legacy category: pieces are values, not references. */
        using iterator_category = std::input_iterator_tag;

        /** The end iterator. */
        iterator() = default;

        /** The first piece of a content slice.
            @param content Bytes between the quotes, doubled quotes kept.
            @param quote Quote character.
        */
        iterator(std::string_view content, char quote) noexcept
            : rest_(content), quote_(quote), end_(content.empty()) {
            if (end_) {
                return;
            }
            take(0);
            if (chunk_.empty()) {
                take(1);
            }
        }

        /** The current piece.
            @return A nonempty slice of the input.
        */
        std::string_view operator*() const noexcept { return chunk_; }

        /** Advance to the next piece.
            @return This iterator.
        */
        iterator& operator++() noexcept {
            if (rest_.empty()) {
                end_ = true;
            } else {
                take(1);
            }
            return *this;
        }

        /** Advance, returning the previous position.
            @return A copy before the increment.
        */
        iterator operator++(int) noexcept {
            auto copy = *this;
            ++*this;
            return copy;
        }

        /** Compare positions.
            @param a First iterator.
            @param b Second iterator.
            @return True for the same piece of the same value, or two ends.
        */
        friend bool operator==(iterator const& a, iterator const& b) noexcept {
            if (a.end_ || b.end_) {
                return a.end_ == b.end_;
            }
            return a.chunk_.data() == b.chunk_.data() && a.chunk_.size() == b.chunk_.size();
        }
    };

    /** An empty range. */
    chunk_range() = default;

    /** The pieces of a content slice.
        @param content Bytes between the quotes.
        @param quote Quote character.
    */
    chunk_range(std::string_view content, char quote) noexcept : content_(content), quote_(quote) {}

    /** The first piece.
        @return An iterator, equal to end() for an empty value.
    */
    [[nodiscard]] iterator begin() const noexcept { return {content_, quote_}; }

    /** Past the last piece.
        @return The end iterator.
    */
    [[nodiscard]] static iterator end() noexcept { return {}; }
};

/** One field of a table, borrowing only the input bytes.

    It exposes the raw slice exactly as encoded (quotes included) and the
    unescaped value: as one contiguous slice when no doubled quote occurs,
    otherwise as chunks or copied into a caller buffer. The view stays valid
    while the input stays alive and unchanged, independently of any index or
    cursor. A default-constructed view is an empty unquoted field.
*/
class field_view {
    friend struct detail::field_access;

    std::string_view raw_;
    std::size_t offset_{};
    std::size_t escapes_{};
    char quote_ = '"';

    field_view(std::string_view raw, std::size_t offset, std::size_t escapes, char quote) noexcept
        : raw_(raw), offset_(offset), escapes_(escapes), quote_(quote) {}

public:
    /** An empty unquoted field. */
    field_view() = default;

    /** The raw slice, quotes and doubled quotes included.
        @return Borrowed input bytes.
    */
    [[nodiscard]] std::string_view encoded_bytes() const noexcept { return raw_; }

    /** Absolute offset of the raw slice in the input.
        @return The offset of the opening quote or of the first byte.
    */
    [[nodiscard]] std::size_t offset() const noexcept { return offset_; }

    /** Whether the field is enclosed in quotes.
        @return True for a quoted field, `""` included.
    */
    [[nodiscard]] bool is_quoted() const noexcept {
        return !raw_.empty() && raw_.front() == quote_;
    }

    /** Number of doubled quotes.
        @return Zero when the value is one contiguous slice.
    */
    [[nodiscard]] std::size_t escapes() const noexcept { return escapes_; }

    /** Whether the value is a contiguous slice of the input.
        @return True when no doubled quote occurs.
    */
    [[nodiscard]] bool is_contiguous() const noexcept { return escapes_ == 0; }

    /** The bytes between the quotes, doubled quotes kept; the raw slice when unquoted.
        @return Borrowed input bytes.
    */
    [[nodiscard]] std::string_view content() const noexcept {
        return is_quoted() ? std::string_view(raw_.data() + 1, raw_.size() - 2) : raw_;
    }

    /** Unescaped size in bytes, in constant time.
        @return The length of the value.
    */
    [[nodiscard]] std::size_t size() const noexcept { return content().size() - escapes_; }

    /** Whether the value is empty.
        @return True for an empty unquoted field and for `""`.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** The value as one slice, when it is one.
        @return The value, or nothing when a doubled quote occurs.
    */
    [[nodiscard]] std::optional<std::string_view> contiguous() const noexcept {
        if (escapes_ != 0) {
            return std::nullopt;
        }
        return content();
    }

    /** The value as pieces of the input, without copying.
        @return A forward range of nonempty slices whose concatenation is the value.
    */
    [[nodiscard]] chunk_range chunks() const noexcept { return {content(), quote_}; }

    /** The value, borrowed when contiguous, otherwise copied into scratch.
        @param scratch Caller storage, used only when a doubled quote occurs.
        @return The value, or insufficient_buffer when scratch is smaller than size().
    */
    [[nodiscard]] boost::system::result<std::string_view> value(
        std::span<char> scratch) const noexcept {
        if (escapes_ == 0) {
            return content();
        }
        auto const n = size();
        if (scratch.size() < n) {
            return make_error_code(errc::insufficient_buffer);
        }
        std::size_t at = 0;
        for (auto const piece : chunks()) {
            std::memcpy(scratch.data() + at, piece.data(), piece.size());
            at += piece.size();
        }
        return std::string_view(scratch.data(), n);
    }

    /** Append the value to a container of characters.
        @tparam String A container with append(char const*, size), such as std::string.
        @param out Destination.
    */
    template <class String>
    void append_to(String& out) const {
        for (auto const piece : chunks()) {
            out.append(piece.data(), piece.size());
        }
    }

    /** Compare the value with text, without copying.
        @param text Expected bytes.
        @return True when the unescaped value equals text.
    */
    [[nodiscard]] bool equals(std::string_view text) const noexcept {
        if (text.size() != size()) {
            return false;
        }
        for (auto const piece : chunks()) {
            if (!text.starts_with(piece)) {
                return false;
            }
            text.remove_prefix(piece.size());
        }
        return true;
    }

    /** Convert the whole value to an exact integer.

        The grammar is an optional `-` followed by decimal digits, nothing
        else: no sign `+`, no space, no locale. Boost.Charconv converts it.
        Quotes do not change the value: `"42"` is 42.
        @tparam T Integer type.
        @return The value, type_mismatch for other text, or integer_overflow
        for a well-formed integer outside the range of T.
    */
    template <integer_target T>
    [[nodiscard]] boost::system::result<T> try_to_integer() const noexcept {
        // validate() keeps every character of a number out of the quote, so
        // a doubled quote is never part of an integer.
        if (escapes_ != 0) {
            return make_error_code(errc::type_mismatch);
        }
        T value{};
        if (auto const e = csv::detail::parse_integer(content(), value); e != errc::success) {
            return make_error_code(e);
        }
        return value;
    }

    /** Convert the whole value to a floating value, correctly rounded.

        The grammar is Boost.Charconv's general format without `+`, space or
        locale, plus the exact spellings `inf`, `-inf`, `nan` and `-nan`.
        @tparam T float or double.
        @return The value, type_mismatch for other text, or unsupported_value
        for a magnitude T cannot hold.
    */
    template <floating_target T>
    [[nodiscard]] boost::system::result<T> try_to_floating() const noexcept {
        // As for integers: no quote character occurs in a floating text.
        if (escapes_ != 0) {
            return make_error_code(errc::type_mismatch);
        }
        T value{};
        if (auto const e = csv::detail::parse_floating(content(), value); e != errc::success) {
            return make_error_code(e);
        }
        return value;
    }

    /** Convert the whole value to bool through explicit spellings.
        @param spellings The texts of true and false, compared as exact bytes.
        @return The value, type_mismatch for another text, unsupported_value
        without spellings, or invalid_argument for an invalid pair.
    */
    [[nodiscard]] boost::system::result<bool> try_to_bool(
        bool_text const& spellings) const noexcept {
        if (auto const e = csv::detail::validate(spellings); e != errc::success) {
            return make_error_code(e);
        }
        if (spellings.true_text.empty()) {
            return make_error_code(errc::unsupported_value);
        }
        if (equals(spellings.true_text)) {
            return true;
        }
        if (equals(spellings.false_text)) {
            return false;
        }
        return make_error_code(errc::type_mismatch);
    }

#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    /** Convert the whole value to an exact integer, throwing on failure.
        @tparam T Integer type.
        @return The value.
        @par Exceptions
        Throws boost::system::system_error with type_mismatch or integer_overflow.
    */
    template <integer_target T>
    [[nodiscard]] T to_integer() const {
        return try_to_integer<T>().value();
    }
#endif
};

namespace detail {

/** Construction of field views by the library's own readers. */
struct field_access {
    /** Build a view of a raw field.
        @param raw The raw slice, quotes included.
        @param offset Its absolute offset.
        @param escapes Doubled quotes in it.
        @param quote Quote character of the dialect.
        @return The view.
    */
    static field_view make(std::string_view raw, std::size_t offset, std::size_t escapes,
                           char quote) noexcept {
        return {raw, offset, escapes, quote};
    }
};

}  // namespace detail

}  // namespace webcpp::data_formats::csv::views

/** Ranges of chunks borrow the input, not the range object. */
template <>
inline constexpr bool
    std::ranges::enable_borrowed_range<webcpp::data_formats::csv::views::chunk_range> = true;

#endif  // WEBCPP_DATA_FORMATS_CSV_VIEWS_FIELD_HPP
