// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_VIEWS_VALUE_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_VIEWS_VALUE_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/ieee.hpp>
#include <webcpp/data_formats/ubjson/detail/machine.hpp>
#include <webcpp/data_formats/ubjson/detail/number.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <boost/system/result.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::ubjson::views {

class array_view;
class object_view;
class value_view;

namespace detail {
struct index_builder;
struct node;
}  // namespace detail

/** One slot of index storage: a value, a key or a container.

    The elements of an optimized array of a fixed-size scalar type (Z T F i U
    I l L d D C) have no slots: they are addressed arithmetically, so a
    binary payload or a large array of nulls costs one slot. Every other slot
    covers at least one input byte, so an index never has more slots than its
    input has bytes. The contents are private.
*/
class index_record {
    friend struct detail::index_builder;
    friend struct detail::node;

    std::size_t begin_{};
    std::size_t payload_{};
    std::size_t end_{};
    // Slots in the subtree including this one; the parent link while open.
    std::size_t next_{};
    // Elements or pairs of a container; payload bytes of a string, key or number.
    std::uint64_t count_{};
    marker type_{};
    marker element_type_{};
    std::uint8_t flags_{};

public:
    /** An unused slot. */
    index_record() = default;
};

namespace detail {

/** Flag of a slot that holds an object key. */
inline constexpr std::uint8_t key_flag = 1;
/** Flag of a value without a marker on the wire: an optimized container's element. */
inline constexpr std::uint8_t typed_flag = 2;
/** Flag of a container that declared its count. */
inline constexpr std::uint8_t counted_flag = 4;
/** Flag of a high-precision number spelled without fraction or exponent. */
inline constexpr std::uint8_t integral_flag = 8;
/** The element index of a node that is a slot, not an element of a collapsed array. */
inline constexpr std::size_t no_element = static_cast<std::size_t>(-1);

/** Whether a container's elements are addressed without slots. */
[[nodiscard]] constexpr bool collapsed(marker type, marker element_type) noexcept {
    return type == marker::array_begin && element_type != marker::none &&
           payload_size(element_type) != variable_size;
}

/** A position in a live index: a slot, or an element of a collapsed array. */
struct node {
    /** The indexed input. */
    byte_view source{};
    /** The first slot of the index. */
    index_record const* records{};
    /** The slot, or the collapsed array that holds the element. */
    std::size_t index{};
    /** The element of a collapsed array, or no_element. */
    std::size_t element{no_element};

    /** The slot itself, or the collapsed array of an element. */
    [[nodiscard]] index_record const& record() const noexcept { return records[index]; }

    /** Whether the node is an element of a collapsed array, without a slot. */
    [[nodiscard]] bool synthesized() const noexcept { return element != no_element; }

    /** The value's marker, or the array's optimized type for an element. */
    [[nodiscard]] marker type() const noexcept {
        return synthesized() ? record().element_type_ : record().type_;
    }

    /** The optimized type of a container, or none. */
    [[nodiscard]] marker element_type() const noexcept {
        return synthesized() ? marker::none : record().element_type_;
    }

    /** Offset of the value's first byte. */
    [[nodiscard]] std::size_t begin() const noexcept {
        if (!synthesized()) {
            return record().begin_;
        }
        return record().payload_ + (element * payload_size(record().element_type_));
    }

    /** Offset of the value's first payload byte. */
    [[nodiscard]] std::size_t payload() const noexcept {
        return synthesized() ? begin() : record().payload_;
    }

    /** Offset one past the value's last byte. */
    [[nodiscard]] std::size_t end() const noexcept {
        return synthesized() ? begin() + payload_size(record().element_type_) : record().end_;
    }

    /** The slot's flags; an element is typed. */
    [[nodiscard]] std::uint8_t flags() const noexcept {
        return synthesized() ? typed_flag : record().flags_;
    }

    /** Elements or pairs of a container, or payload bytes of a text. */
    [[nodiscard]] std::uint64_t count() const noexcept {
        return synthesized() ? 0 : record().count_;
    }

    /** Slots in the node's subtree, itself included. */
    [[nodiscard]] std::size_t subtree() const noexcept {
        return synthesized() ? 0 : record().next_;
    }

    /** Whether the node is an array whose elements have no slots. */
    [[nodiscard]] bool is_collapsed() const noexcept {
        return !synthesized() && collapsed(record().type_, record().element_type_);
    }

    /** Input bytes between two offsets. */
    [[nodiscard]] byte_view bytes(std::size_t from, std::size_t to) const noexcept {
        return source.subspan(from, to - from);
    }

    /** Slots in the subtree of another slot of the same index. */
    [[nodiscard]] std::size_t subtree_at(std::size_t slot) const noexcept {
        return records[slot].next_;
    }
};

/** Iteration over the children of a container. */
template <bool Pairs>
class child_iterator;

}  // namespace detail

/** A read-only value borrowing a complete index and its input.

    A handle is a few words; copying it copies the reference. The input bytes
    and the index storage must outlive it. Moving the document_view keeps
    handles valid; destroying it or its storage does not.
*/
class value_view {
    friend class array_view;
    friend class object_view;
    friend class document_view;
    template <bool>
    friend class detail::child_iterator;

    detail::node n_;

    explicit value_view(detail::node n) noexcept : n_(n) {}

    [[nodiscard]] static boost::system::error_code mismatch() noexcept {
        return make_error_code(errc::type_mismatch);
    }

public:
    /** The data model kind.
        @return The kind of the value's marker.
    */
    [[nodiscard]] ubjson::kind kind() const noexcept { return kind_of(n_.type()); }

    /** The value's marker; an element of an optimized container has its
        container's type and no marker on the wire.
        @return Z T F i U I l L d D H C S [ or {.
    */
    [[nodiscard]] marker type() const noexcept { return n_.type(); }

    /** Whether the value has no marker on the wire.
        @return True for an element or member value of an optimized container.
    */
    [[nodiscard]] bool typed() const noexcept { return (n_.flags() & detail::typed_flag) != 0; }

    /** Check for null. @return True for Z. */
    [[nodiscard]] bool is_null() const noexcept { return kind() == kind::null; }

    /** Check for a boolean. @return True for T or F. */
    [[nodiscard]] bool is_bool() const noexcept { return kind() == kind::boolean; }

    /** Check for an integer. @return True for i U I l L. */
    [[nodiscard]] bool is_integer() const noexcept { return kind() == kind::integer; }

    /** Check for a floating value. @return True for d D. */
    [[nodiscard]] bool is_floating() const noexcept { return kind() == kind::floating; }

    /** Check for a high-precision number. @return True for H. */
    [[nodiscard]] bool is_high_precision() const noexcept { return kind() == kind::high_precision; }

    /** Check for a char. @return True for C. */
    [[nodiscard]] bool is_char() const noexcept { return kind() == kind::character; }

    /** Check for a string. @return True for S. */
    [[nodiscard]] bool is_string() const noexcept { return kind() == kind::string; }

    /** Check for an array. @return True for [. */
    [[nodiscard]] bool is_array() const noexcept { return kind() == kind::array; }

    /** Check for an object. @return True for {. */
    [[nodiscard]] bool is_object() const noexcept { return kind() == kind::object; }

    /** Locate the value in the input.
        @return The half-open interval of its encoding.
    */
    [[nodiscard]] ubjson::source_range source_range() const noexcept {
        return {.begin = n_.begin(), .end = n_.end()};
    }

    /** The original encoding of the value.

        The marker, length or header, payload and, for an unsized container,
        its closing marker; a typed element has no marker.
        @return Bytes borrowed from the input.
    */
    [[nodiscard]] byte_view encoded_bytes() const noexcept {
        return n_.bytes(n_.begin(), n_.end());
    }

    /** The payload without marker, length or header.

        Scalars yield their fixed bytes, strings and numbers their text, and a
        container its body without the closing marker: for an optimized array
        of a fixed-size type, exactly the element bytes.
        @return Bytes borrowed from the input.
    */
    [[nodiscard]] byte_view payload_bytes() const noexcept {
        auto end = n_.end();
        if ((kind() == kind::array || kind() == kind::object) &&
            ((n_.flags() & detail::counted_flag) == 0)) {
            --end;
        }
        return n_.bytes(n_.payload(), end);
    }

    /** Read a boolean.
        @return The value, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<bool> as_bool() const noexcept {
        if (!is_bool()) {
            return mismatch();
        }
        return type() == marker::boolean_true;
    }

    /** Convert exactly to an integer type.

        Integers convert with a range check. A high-precision number converts
        when its value is an integer, whatever its spelling. Floating values
        never convert.
        @tparam T Destination type.
        @return The value; type_mismatch for another kind; integer_overflow
        when T cannot hold it; unsupported_value for a non-integral number.
    */
    template <integer_target T>
    [[nodiscard]] boost::system::result<T> as_integer() const noexcept {
        if (is_high_precision()) {
            return ubjson::detail::number_to_integer<T>(as_text(payload_bytes()));
        }
        if (!is_integer()) {
            return mismatch();
        }
        auto const v = ubjson::detail::decode_integer(type(), payload_bytes().data());
        if (!std::in_range<T>(v)) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(v);
    }

    /** Read a float exactly.
        @return The bits of d unchanged, or the value of D when float holds it
        exactly (signed zero, infinities and a NaN whose payload fits
        included); unsupported_value otherwise; type_mismatch for another kind.
    */
    [[nodiscard]] boost::system::result<float> as_float() const noexcept {
        if (!is_floating()) {
            return mismatch();
        }
        auto const bits = ubjson::detail::decode_bits(type(), payload_bytes().data());
        if (type() == marker::float32) {
            return std::bit_cast<float>(static_cast<std::uint32_t>(bits));
        }
        auto const narrow = ubjson::detail::exact_binary32(bits);
        if (!narrow) {
            return make_error_code(errc::unsupported_value);
        }
        return std::bit_cast<float>(*narrow);
    }

    /** Read a double exactly.
        @return The bits of D unchanged, or the value of d widened exactly (a
        NaN keeps its payload); type_mismatch for another kind.
    */
    [[nodiscard]] boost::system::result<double> as_double() const noexcept {
        if (!is_floating()) {
            return mismatch();
        }
        auto const bits = ubjson::detail::decode_bits(type(), payload_bytes().data());
        if (type() == marker::float32) {
            return std::bit_cast<double>(
                ubjson::detail::widen_binary32(static_cast<std::uint32_t>(bits)));
        }
        return std::bit_cast<double>(bits);
    }

    /** Read a char.
        @return The character, at most 127, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<char> as_char() const noexcept {
        if (!is_char()) {
            return mismatch();
        }
        return static_cast<char>(std::to_integer<std::uint8_t>(payload_bytes()[0]));
    }

    /** Borrow text: a string, or a char as a one-character text.
        @return Validated UTF-8 from the input, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::string_view> as_string() const noexcept {
        if (!is_string() && !is_char()) {
            return mismatch();
        }
        return as_text(payload_bytes());
    }

    /** Borrow the exact spelling of a high-precision number.
        @return Text accepted by the JSON number grammar, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::string_view> as_high_precision() const noexcept {
        if (!is_high_precision()) {
            return mismatch();
        }
        return as_text(payload_bytes());
    }

    /** Whether a high-precision number is spelled without fraction or exponent.
        @return True for an integral spelling; false for any other value.
    */
    [[nodiscard]] bool integral_spelling() const noexcept {
        return (n_.flags() & detail::integral_flag) != 0;
    }

    /** Borrow binary data: UBJSON has no binary type, and Draft 12 represents
        binary as an optimized uint8 array, `[$U#n` followed by n bytes.
        @return The element bytes, or type_mismatch for any other value.
    */
    [[nodiscard]] boost::system::result<byte_view> as_binary() const noexcept {
        if (!is_array() || n_.element_type() != marker::uint8) {
            return mismatch();
        }
        return payload_bytes();
    }

    /** Borrow array elements.
        @return The range, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<array_view> as_array() const noexcept;

    /** Borrow object members.
        @return The range, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<object_view> as_object() const noexcept;

    /** Find an array element in time linear in its position (constant for an
        optimized fixed-size array).
        @param index Zero-based position.
        @return The element, type_mismatch or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::size_t index) const noexcept;

    /** Find an object member by its exact key.
        @param key Key bytes.
        @return The value, type_mismatch or key_not_found.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::string_view key) const noexcept;

    /** Find an object member by a key literal.
        @tparam N Array extent including the terminator.
        @param key Key characters.
        @return The value, type_mismatch or key_not_found.
    */
    template <std::size_t N>
    // A string literal's array keeps its length in its type.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    [[nodiscard]] boost::system::result<value_view> at(char const (&key)[N]) const noexcept {
        return at(std::string_view(key, N - 1));
    }
};

namespace detail {

/** A forward iterator over children: values, or key and value pairs. */
template <bool Pairs>
class child_iterator {
    node n_{};

    [[nodiscard]] node value_node() const noexcept {
        if constexpr (Pairs) {
            return {
                .source = n_.source,
                .records = n_.records,
                .index = n_.index + 1,
                .element = no_element,
            };
        } else {
            return n_;
        }
    }

public:
    /** Forward traversal returning handles by value. */
    using iterator_concept = std::forward_iterator_tag;
    /** Legacy algorithms see an input iterator yielding values. */
    using iterator_category = std::input_iterator_tag;
    /** Signed distance. */
    using difference_type = std::ptrdiff_t;
    /** A value, or a key and its value. */
    using value_type =
        std::conditional_t<Pairs, std::pair<std::string_view, value_view>, value_view>;
    /** Handles are returned by value. */
    using reference = value_type;
    /** No address of a temporary handle is exposed. */
    using pointer = void;

    /** A singular iterator. */
    child_iterator() = default;

    /** Position at a slot or a synthesized element.
        @param n Position in the index.
    */
    explicit child_iterator(node n) noexcept : n_(n) {}

    /** The current child.
        @return A value handle, or the key text and the value handle.
    */
    [[nodiscard]] reference operator*() const noexcept {
        if constexpr (Pairs) {
            return {as_text(n_.bytes(n_.payload(), n_.end())), value_view{value_node()}};
        } else {
            return value_view{n_};
        }
    }

    /** The current key as a handle, with its exact length prefix.
        @return A string handle for the key.
    */
    [[nodiscard]] value_view key_view() const noexcept
        requires Pairs
    {
        return value_view{n_};
    }

    /** Advance by one child, skipping nested subtrees in constant time.
        @return This iterator.
    */
    child_iterator& operator++() noexcept {
        if (n_.synthesized()) {
            ++n_.element;
        } else if constexpr (Pairs) {
            auto const value = n_.index + 1;
            n_.index = value + n_.subtree_at(value);
        } else {
            n_.index += n_.subtree();
        }
        return *this;
    }

    /** Advance, returning the previous position.
        @return A copy before advancing.
    */
    child_iterator operator++(int) noexcept {
        auto copy = *this;
        ++*this;
        return copy;
    }

    /** Compare positions in the same index.
        @return True for the same child.
    */
    friend bool operator==(child_iterator const& a, child_iterator const& b) noexcept {
        return a.n_.records == b.n_.records && a.n_.index == b.n_.index &&
               a.n_.element == b.n_.element;
    }
};

}  // namespace detail

/** A forward range of array elements, sized in constant time. */
class array_view : public std::ranges::view_base {
    friend class value_view;
    detail::node n_;

    explicit array_view(detail::node n) noexcept : n_(n) {}

public:
    /** Iterator over elements. */
    using iterator = detail::child_iterator<false>;
    /** The same iterator. */
    using const_iterator = iterator;
    /** Element handles. */
    using value_type = value_view;

    /** The first element.
        @return Begin iterator.
    */
    [[nodiscard]] iterator begin() const noexcept {
        if (n_.is_collapsed()) {
            return iterator(
                {.source = n_.source, .records = n_.records, .index = n_.index, .element = 0});
        }
        return iterator({
            .source = n_.source,
            .records = n_.records,
            .index = n_.index + 1,
            .element = detail::no_element,
        });
    }

    /** Past the last element.
        @return End iterator.
    */
    [[nodiscard]] iterator end() const noexcept {
        if (n_.is_collapsed()) {
            return iterator({
                .source = n_.source,
                .records = n_.records,
                .index = n_.index,
                .element = static_cast<std::size_t>(n_.count()),
            });
        }
        return iterator({
            .source = n_.source,
            .records = n_.records,
            .index = n_.index + n_.subtree(),
            .element = detail::no_element,
        });
    }

    /** Number of elements.
        @return The element count.
    */
    [[nodiscard]] std::size_t size() const noexcept { return static_cast<std::size_t>(n_.count()); }

    /** Whether the array has no element.
        @return True when empty.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** The optimized element type.
        @return The marker after $, or marker::none.
    */
    /** The optimized type of a container, or none. */
    [[nodiscard]] marker element_type() const noexcept { return n_.element_type(); }

    /** Whether the array declared its count.
        @return True for a counted array.
    */
    [[nodiscard]] bool counted() const noexcept { return (n_.flags() & detail::counted_flag) != 0; }

    /** Find an element.
        @param index Zero-based position.
        @return The element or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::size_t index) const noexcept {
        if (index >= size()) {
            return make_error_code(errc::index_out_of_range);
        }
        if (n_.is_collapsed()) {
            return value_view(
                {.source = n_.source, .records = n_.records, .index = n_.index, .element = index});
        }
        auto it = begin();
        for (std::size_t i = 0; i < index; ++i) {
            ++it;
        }
        return *it;
    }
};

/** A forward range of object members in input order, sized in constant time. */
class object_view : public std::ranges::view_base {
    friend class value_view;
    detail::node n_;

    explicit object_view(detail::node n) noexcept : n_(n) {}

public:
    /** Iterator over members. */
    using iterator = detail::child_iterator<true>;
    /** The same iterator. */
    using const_iterator = iterator;
    /** A key and its value. */
    using value_type = iterator::value_type;

    /** The first member.
        @return Begin iterator.
    */
    [[nodiscard]] iterator begin() const noexcept {
        return iterator({
            .source = n_.source,
            .records = n_.records,
            .index = n_.index + 1,
            .element = detail::no_element,
        });
    }

    /** Past the last member.
        @return End iterator.
    */
    [[nodiscard]] iterator end() const noexcept {
        return iterator({
            .source = n_.source,
            .records = n_.records,
            .index = n_.index + n_.subtree(),
            .element = detail::no_element,
        });
    }

    /** Number of members.
        @return The pair count.
    */
    [[nodiscard]] std::size_t size() const noexcept { return static_cast<std::size_t>(n_.count()); }

    /** Whether the object has no member.
        @return True when empty.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** The optimized value type.
        @return The marker after $, or marker::none.
    */
    /** The optimized type of a container, or none. */
    [[nodiscard]] marker element_type() const noexcept { return n_.element_type(); }

    /** Whether the object declared its count.
        @return True for a counted object.
    */
    [[nodiscard]] bool counted() const noexcept { return (n_.flags() & detail::counted_flag) != 0; }

    /** Find the first member with a key, in one pass.
        @param key Exact key bytes.
        @return Its iterator, or end().
    */
    [[nodiscard]] iterator find(std::string_view key) const noexcept {
        auto const last = end();
        for (auto it = begin(); it != last; ++it) {
            if ((*it).first == key) {
                return it;
            }
        }
        return last;
    }

    /** Find the value of the first member with a key.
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
};

inline boost::system::result<array_view> value_view::as_array() const noexcept {
    if (!is_array()) {
        return mismatch();
    }
    return array_view{n_};
}

inline boost::system::result<object_view> value_view::as_object() const noexcept {
    if (!is_object()) {
        return mismatch();
    }
    return object_view{n_};
}

inline boost::system::result<value_view> value_view::at(std::size_t index) const noexcept {
    auto range = as_array();
    if (!range) {
        return range.error();
    }
    return range.unsafe_value().at(index);
}

inline boost::system::result<value_view> value_view::at(std::string_view key) const noexcept {
    auto range = as_object();
    if (!range) {
        return range.error();
    }
    return range.unsafe_value().at(key);
}

}  // namespace webcpp::data_formats::ubjson::views

// The standard lets a program specialize enable_borrowed_range for its own types, which the
// check of the std namespace cannot tell from a modification.
// NOLINTNEXTLINE(bugprone-std-namespace-modification,cert-dcl58-cpp)
namespace std::ranges {
/** An array view references index storage, not its own. */
template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::ubjson::views::array_view> = true;
/** An object view references index storage, not its own. */
template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::ubjson::views::object_view> =
    true;
}  // namespace std::ranges

#endif  // WEBCPP_DATA_FORMATS_UBJSON_VIEWS_VALUE_HPP
