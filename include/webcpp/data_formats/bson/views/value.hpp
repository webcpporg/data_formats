// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_VIEWS_VALUE_HPP
#define WEBCPP_DATA_FORMATS_BSON_VIEWS_VALUE_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/system/result.hpp>

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::bson::views {

class document_view;
class array_view;
class object_view;
struct code_with_scope_view;

/** One slot of a view index: a value, its element and its subtree.

    Records are laid out in document order; a container's children follow
    it and `next` skips its whole subtree in constant time. Offsets fit in
    32 bits because a BSON document never exceeds format_max_size bytes.
    The fields are private to the library; declare arrays of records only to
    give parse_view fixed storage.
*/
struct index_record {
    /** Offset of the element's type byte; the value's offset for a root or a scope. */
    std::uint32_t element{};
    /** Offset of the value's first byte. */
    std::uint32_t value{};
    /** Exclusive end of the value. */
    std::uint32_t end{};
    /** Index of the first record after this subtree. */
    std::uint32_t next{};
    /** Direct children of a document or array; 1 for a code with scope (its scope). */
    std::uint32_t count{};
    /** The BSON type of the value. */
    // Zero, no type until the index sets it: BSON spends the byte 0x00 on a document's end.
    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization)
    element_type type{};
};

namespace detail {

/** A borrowed position in a live index. */
struct node {
    /** The indexed input. */
    std::byte const* source{};
    /** The index records. */
    index_record const* records{};
    /** The position of this value's record. */
    std::uint32_t at{};

    /** The record of this value. */
    [[nodiscard]] index_record const& record() const noexcept { return records[at]; }

    /** Another position in the same index. */
    [[nodiscard]] node child(std::uint32_t i) const noexcept {
        return {.source = source, .records = records, .at = i};
    }
};

template <bool Pairs>
class child_iterator;

/** The type_mismatch result of an accessor. */
template <class T>
[[nodiscard]] boost::system::result<T> mismatch() noexcept {
    return make_error_code(errc::type_mismatch);
}

}  // namespace detail

/** A read-only BSON value borrowing a live index and its immutable input.

    The input and the document_view must outlive the handle and every span
    or range taken from it; spans taken from it depend only on the input.
    All validation happened when the index was built, so accessors only
    check the requested type.
*/
class value_view {
    friend class document_view;
    friend class array_view;
    friend class object_view;
    template <bool>
    friend class detail::child_iterator;

    detail::node n_;

    explicit value_view(detail::node n) noexcept : n_(n) {}

    [[nodiscard]] index_record const& rec() const noexcept { return n_.record(); }

    [[nodiscard]] std::byte const* ptr(std::size_t offset) const noexcept {
        return n_.source + offset;
    }

    [[nodiscard]] byte_view range(std::size_t from, std::size_t to) const noexcept {
        return {ptr(from), to - from};
    }

    [[nodiscard]] std::string_view text_at(std::size_t length_field) const noexcept {
        auto const n = static_cast<std::size_t>(bson::detail::load_i32(ptr(length_field)));
        return as_text(range(length_field + 4, length_field + 4 + n - 1));
    }

    [[nodiscard]] bson::object_id id_at(std::size_t offset) const noexcept {
        bson::object_id id;
        std::memcpy(id.bytes.data(), ptr(offset), id.bytes.size());
        return id;
    }

    [[nodiscard]] std::uint64_t u64() const noexcept {
        return bson::detail::load_le<std::uint64_t>(ptr(rec().value));
    }

public:
    /** The BSON type.
        @return The element type of the value.
    */
    [[nodiscard]] element_type kind() const noexcept { return rec().type; }

    /** Check a type.
        @param t Expected type.
        @return True when kind() is t.
    */
    [[nodiscard]] bool is(element_type t) const noexcept { return kind() == t; }

    /** Check for an embedded document or a root.
        @return True when the value is an embedded document or a root.
    */
    [[nodiscard]] bool is_document() const noexcept { return is(element_type::document); }

    /** Check for an array.
        @return True when the value is an array.
    */
    [[nodiscard]] bool is_array() const noexcept { return is(element_type::array); }

    /** Check for a string.
        @return True when the value is a string.
    */
    [[nodiscard]] bool is_string() const noexcept { return is(element_type::string); }

    /** Check for null.
        @return True when the value is null.
    */
    [[nodiscard]] bool is_null() const noexcept { return is(element_type::null); }

    /** Check for undefined.
        @return True when the value is undefined.
    */
    [[nodiscard]] bool is_undefined() const noexcept { return is(element_type::undefined); }

    /** Check for min key.
        @return True when the value is min key.
    */
    [[nodiscard]] bool is_min_key() const noexcept { return is(element_type::min_key); }

    /** Check for max key.
        @return True when the value is max key.
    */
    [[nodiscard]] bool is_max_key() const noexcept { return is(element_type::max_key); }

    /** The offset of the value's first byte in the input.
        @return An absolute offset.
    */
    [[nodiscard]] std::size_t offset() const noexcept { return rec().value; }

    /** The exact original encoding of the value, without its type byte and key.
        @return The interval [offset(), end) of the input.
    */
    [[nodiscard]] byte_view encoded_bytes() const noexcept { return range(rec().value, rec().end); }

    /** The exact original element: type byte, key and value.
        @return The element's interval, or encoded_bytes() for a root or a scope.
    */
    [[nodiscard]] byte_view element_bytes() const noexcept {
        return range(rec().element, rec().end);
    }

    /** The element name, as encoded.
        @return The key of a document member, the index key of an array
        element, or an empty view for a root or a scope.
    */
    [[nodiscard]] std::string_view key() const noexcept {
        auto const& r = rec();
        if (r.element == r.value) {
            return {};
        }
        return as_text(range(r.element + 1, r.value - 1));
    }

    /** The payload of the value.

        Strings, code and symbols: the content without length and terminator.
        Binary: the data (the inner payload for subtype 0x02). Documents and
        arrays: the element list without length and terminator. Every other
        type: encoded_bytes().
        @return Borrowed input bytes.
    */
    [[nodiscard]] byte_view payload() const noexcept {
        auto const& r = rec();
        switch (r.type) {
            case element_type::string:
            case element_type::javascript:
            case element_type::symbol:
            case element_type::document:
            case element_type::array: return range(r.value + 4, r.end - 1);
            case element_type::binary: {
                auto const sub = static_cast<std::uint8_t>(*ptr(r.value + 4));
                return range(r.value + (sub == binary_subtype::binary_old ? 9 : 5), r.end);
            }
            default: return encoded_bytes();
        }
    }

    /** Read a double.
        @return The value with its bits preserved, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<double> as_double() const noexcept {
        if (!is(element_type::float64)) {
            return detail::mismatch<double>();
        }
        return std::bit_cast<double>(u64());
    }

    /** Borrow a string.
        @return The UTF-8 content, embedded zeroes included, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::string_view> as_string() const noexcept {
        if (!is(element_type::string)) {
            return detail::mismatch<std::string_view>();
        }
        return text_at(rec().value);
    }

    /** Borrow JavaScript code.
        @return The code, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::string_view> as_javascript() const noexcept {
        if (!is(element_type::javascript)) {
            return detail::mismatch<std::string_view>();
        }
        return text_at(rec().value);
    }

    /** Borrow a symbol.
        @return The symbol's text, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::string_view> as_symbol() const noexcept {
        if (!is(element_type::symbol)) {
            return detail::mismatch<std::string_view>();
        }
        return text_at(rec().value);
    }

    /** Borrow binary data.
        @return The subtype and data, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<binary_view> as_binary() const noexcept {
        if (!is(element_type::binary)) {
            return detail::mismatch<binary_view>();
        }
        return binary_view{
            .subtype = static_cast<std::uint8_t>(*ptr(rec().value + 4)),
            .data = payload(),
        };
    }

    /** Read an ObjectId.
        @return A copy of the 12 bytes, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<bson::object_id> as_object_id() const noexcept {
        if (!is(element_type::object_id)) {
            return detail::mismatch<bson::object_id>();
        }
        return id_at(rec().value);
    }

    /** Read a boolean.
        @return The value, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<bool> as_bool() const noexcept {
        if (!is(element_type::boolean)) {
            return detail::mismatch<bool>();
        }
        return *ptr(rec().value) != std::byte{0};
    }

    /** Read a UTC datetime.
        @return Milliseconds since the Unix epoch, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::int64_t> as_datetime() const noexcept {
        if (!is(element_type::datetime)) {
            return detail::mismatch<std::int64_t>();
        }
        return static_cast<std::int64_t>(u64());
    }

    /** Borrow a regular expression.
        @return The pattern and options, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<regex_view> as_regex() const noexcept {
        if (!is(element_type::regex)) {
            return detail::mismatch<regex_view>();
        }
        // The index checked the encoding: the pattern, 0x00, the options, 0x00.
        auto pattern = as_text(encoded_bytes());
        auto options = pattern;
        pattern.remove_suffix(pattern.size() - pattern.find('\0'));
        options.remove_prefix(pattern.size() + 1);
        options.remove_suffix(1);
        return regex_view{.pattern = pattern, .options = options};
    }

    /** Borrow a DBPointer.
        @return The namespace and ObjectId, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<db_pointer_view> as_db_pointer() const noexcept {
        if (!is(element_type::db_pointer)) {
            return detail::mismatch<db_pointer_view>();
        }
        return db_pointer_view{.collection = text_at(rec().value), .id = id_at(rec().end - 12)};
    }

    /** Read an int32.
        @return The value, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::int32_t> as_int32() const noexcept {
        if (!is(element_type::int32)) {
            return detail::mismatch<std::int32_t>();
        }
        return bson::detail::load_i32(ptr(rec().value));
    }

    /** Read a timestamp.
        @return Increment and seconds, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<bson::timestamp> as_timestamp() const noexcept {
        if (!is(element_type::timestamp)) {
            return detail::mismatch<bson::timestamp>();
        }
        auto const v = u64();
        return bson::timestamp{
            .increment = static_cast<std::uint32_t>(v),
            .seconds = static_cast<std::uint32_t>(v >> 32U),
        };
    }

    /** Read an int64.
        @return The value, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::int64_t> as_int64() const noexcept {
        if (!is(element_type::int64)) {
            return detail::mismatch<std::int64_t>();
        }
        return static_cast<std::int64_t>(u64());
    }

    /** Read a decimal128.
        @return A copy of the 16 bytes, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<bson::decimal128> as_decimal128() const noexcept {
        if (!is(element_type::decimal128)) {
            return detail::mismatch<bson::decimal128>();
        }
        bson::decimal128 d;
        std::memcpy(d.bytes.data(), ptr(rec().value), d.bytes.size());
        return d;
    }

    /** Convert an int32 or int64 exactly to an integer type.
        @tparam T Integral type other than bool.
        @return The value, type_mismatch for another BSON type, or
        integer_overflow when T cannot hold it.
    */
    template <class T>
        requires std::integral<T> && (!std::same_as<T, bool>)
    [[nodiscard]] boost::system::result<T> to_integer() const noexcept {
        std::int64_t v{};
        if (is(element_type::int32)) {
            v = bson::detail::load_i32(ptr(rec().value));
        } else if (is(element_type::int64)) {
            v = static_cast<std::int64_t>(u64());
        } else {
            return detail::mismatch<T>();
        }
        if (!std::in_range<T>(v)) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(v);
    }

    /** View the elements of an embedded document.
        @return The members, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<object_view> as_document() const noexcept;

    /** View the elements of an array.
        @return The elements, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<array_view> as_array() const noexcept;

    /** View a code with scope.
        @return The code and the scope's members, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<code_with_scope_view> as_code_with_scope() const noexcept;

    /** The first member of a document with a key.
        @param key Exact key bytes.
        @return The value, type_mismatch, or key_not_found.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::string_view key) const noexcept;

    /** The element of an array at a position.
        @param index Zero-based position.
        @return The value, type_mismatch, or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::size_t index) const noexcept;
};

namespace detail {

/** A forward iterator over the direct children of a record. */
template <bool Pairs>
class child_iterator {
    node n_{};

public:
    /** The iterator models std::forward_iterator. */
    using iterator_concept = std::forward_iterator_tag;
    /** Algorithms that need references see an input iterator. */
    using iterator_category = std::input_iterator_tag;
    /** Signed distance. */
    using difference_type = std::ptrdiff_t;
    /** A key and value pair, or a value. */
    using value_type =
        std::conditional_t<Pairs, std::pair<std::string_view, value_view>, value_view>;
    /** Values are returned by value. */
    using reference = value_type;
    /** No address of a temporary is exposed. */
    using pointer = void;

    /** A singular iterator. */
    child_iterator() = default;

    /** Position on a record. */
    explicit child_iterator(node n) noexcept : n_(n) {}

    /** The current child. */
    [[nodiscard]] reference operator*() const noexcept;

    /** Move to the next sibling in constant time. */
    child_iterator& operator++() noexcept {
        n_.at = n_.record().next;
        return *this;
    }

    /** Move to the next sibling, returning the old position. */
    child_iterator operator++(int) noexcept {
        auto copy = *this;
        ++*this;
        return copy;
    }

    /** Compare positions in the same index. */
    friend bool operator==(child_iterator const& a, child_iterator const& b) noexcept {
        return a.n_.records == b.n_.records && a.n_.at == b.n_.at;
    }
};

}  // namespace detail

/** The members of a document, in encoded order, repeated names included.

    A forward, sized, borrowed range of key and value pairs.
*/
class object_view : public std::ranges::view_base {
    friend class value_view;
    friend class document_view;

    detail::node n_;

    explicit object_view(detail::node n) noexcept : n_(n) {}

public:
    /** Forward iterator over the members. */
    using iterator = detail::child_iterator<true>;
    /** Read-only iterator. */
    using const_iterator = iterator;
    /** A borrowed key and its value. */
    using value_type = iterator::value_type;

    /** The first member.
        @return An iterator, equal to end() for an empty document.
    */
    [[nodiscard]] iterator begin() const noexcept { return iterator{n_.child(n_.at + 1)}; }

    /** Past the last member.
        @return The end iterator.
    */
    [[nodiscard]] iterator end() const noexcept { return iterator{n_.child(n_.record().next)}; }

    /** The number of members, repeated names counted separately.
        @return The member count.
    */
    [[nodiscard]] std::size_t size() const noexcept { return n_.record().count; }

    /** Whether the document has no member.
        @return True when empty.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** The first member with a key.
        @param key Exact key bytes.
        @return The member, or end().
    */
    [[nodiscard]] iterator find(std::string_view key) const noexcept {
        for (auto it = begin(); it != end(); ++it) {
            if ((*it).first == key) {
                return it;
            }
        }
        return end();
    }

    /** The number of members with a key.
        @param key Exact key bytes.
        @return How many times it occurs.
    */
    [[nodiscard]] std::size_t count(std::string_view key) const noexcept {
        std::size_t n = 0;
        for (auto const& [k, v] : *this) {
            n += static_cast<std::size_t>(k == key);
        }
        return n;
    }

    /** The value of the first member with a key.
        @param key Exact key bytes.
        @return The value, or key_not_found.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::string_view key) const noexcept {
        auto const it = find(key);
        if (it == end()) {
            return make_error_code(errc::key_not_found);
        }
        return (*it).second;
    }

    /** The exact original encoding of the document.
        @return Its length field through its terminator.
    */
    [[nodiscard]] byte_view encoded_bytes() const noexcept {
        auto const& r = n_.record();
        return {n_.source + r.value, r.end - r.value};
    }
};

/** The elements of an array, in order.

    A forward, sized, borrowed range of values.
*/
class array_view : public std::ranges::view_base {
    friend class value_view;

    detail::node n_;

    explicit array_view(detail::node n) noexcept : n_(n) {}

public:
    /** Forward iterator over the elements. */
    using iterator = detail::child_iterator<false>;
    /** Read-only iterator. */
    using const_iterator = iterator;
    /** A value. */
    using value_type = value_view;

    /** The first element.
        @return An iterator, equal to end() for an empty array.
    */
    [[nodiscard]] iterator begin() const noexcept { return iterator{n_.child(n_.at + 1)}; }

    /** Past the last element.
        @return The end iterator.
    */
    [[nodiscard]] iterator end() const noexcept { return iterator{n_.child(n_.record().next)}; }

    /** The number of elements.
        @return The element count.
    */
    [[nodiscard]] std::size_t size() const noexcept { return n_.record().count; }

    /** Whether the array has no element.
        @return True when empty.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** The element at a position, in time linear in the position.
        @param index Zero-based position.
        @return The value, or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::size_t index) const noexcept {
        if (index >= size()) {
            return make_error_code(errc::index_out_of_range);
        }
        auto it = begin();
        for (std::size_t i = 0; i < index; ++i) {
            ++it;
        }
        return *it;
    }

    /** The exact original encoding of the array.
        @return Its length field through its terminator.
    */
    [[nodiscard]] byte_view encoded_bytes() const noexcept {
        auto const& r = n_.record();
        return {n_.source + r.value, r.end - r.value};
    }
};

/** A code with scope borrowed from its encoding. */
struct code_with_scope_view {
    /** The JavaScript code. */
    std::string_view code;
    /** The members of the scope document. */
    object_view scope;
};

template <bool Pairs>
inline auto detail::child_iterator<Pairs>::operator*() const noexcept -> reference {
    value_view const v{n_};
    if constexpr (Pairs) {
        return {v.key(), v};
    } else {
        return v;
    }
}

inline boost::system::result<object_view> value_view::as_document() const noexcept {
    if (!is_document()) {
        return detail::mismatch<object_view>();
    }
    return object_view{n_};
}

inline boost::system::result<array_view> value_view::as_array() const noexcept {
    if (!is_array()) {
        return detail::mismatch<array_view>();
    }
    return array_view{n_};
}

inline boost::system::result<code_with_scope_view> value_view::as_code_with_scope() const noexcept {
    if (!is(element_type::javascript_with_scope)) {
        return detail::mismatch<code_with_scope_view>();
    }
    return code_with_scope_view{
        .code = text_at(rec().value + 4),
        .scope = object_view{n_.child(n_.at + 1)},
    };
}

inline boost::system::result<value_view> value_view::at(std::string_view key) const noexcept {
    auto const members = as_document();
    if (!members) {
        return members.error();
    }
    return members.unsafe_value().at(key);
}

inline boost::system::result<value_view> value_view::at(std::size_t index) const noexcept {
    auto const elements = as_array();
    if (!elements) {
        return elements.error();
    }
    return elements.unsafe_value().at(index);
}

}  // namespace webcpp::data_formats::bson::views

// The standard explicitly permits enable_borrowed_range specializations for
// program-defined types.
// NOLINTNEXTLINE(bugprone-std-namespace-modification,cert-dcl58-cpp)
namespace std::ranges {
/** Member ranges borrow the index, never own it. */
template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::bson::views::object_view> = true;
/** Element ranges borrow the index, never own it. */
template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::bson::views::array_view> = true;
}  // namespace std::ranges

#endif  // WEBCPP_DATA_FORMATS_BSON_VIEWS_VALUE_HPP
