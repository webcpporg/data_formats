// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_VIEWS_VALUE_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_VIEWS_VALUE_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/detail/float.hpp>
#include <webcpp/data_formats/message_pack/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/timestamp.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <boost/system/result.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::message_pack::views {

class document_view;
class value_view;
class array_view;
class map_view;

namespace detail {

template <class>
struct index_builder;
struct node_ref;
class element_iterator;
class entry_iterator;
class preorder_iterator;

/** One index slot: the encoded interval of a value and the size of its subtree.
    @tparam Word Unsigned storage of offsets and record counts.
*/
template <class Word>
class record {
    template <class>
    friend struct index_builder;
    friend struct node_ref;

    Word begin_{};
    Word end_{};
    // The one-based parent while the container is open, then the number of
    // records of the subtree, itself included.
    Word link_{};

public:
    /** An unused slot. */
    record() = default;
};

/** Twelve-byte slots for inputs up to 4 GiB. */
using compact_record = record<std::uint32_t>;

}  // namespace detail

/** Caller storage for one indexed value; any input size. */
using index_record = detail::record<std::size_t>;

namespace detail {

/** The records of a document and the input they describe. Exactly one pointer is set. */
struct table {
    /** Validated, immutable input. */
    byte_view source{};
    /** Compact records, if active. */
    compact_record const* compact{};
    /** Native-width records, if active. */
    index_record const* wide{};
};

/** A record of a live table. */
struct node_ref {
    /** The table of the document. */
    table const* records{};
    /** Preorder record number. */
    std::size_t index{};

    /** First encoded byte. */
    [[nodiscard]] std::size_t begin() const noexcept {
        return (records->compact != nullptr) ? records->compact[index].begin_
                                             : records->wide[index].begin_;
    }

    /** Byte after the value. */
    [[nodiscard]] std::size_t end() const noexcept {
        return (records->compact != nullptr) ? records->compact[index].end_
                                             : records->wide[index].end_;
    }

    /** Records in the subtree, itself included. */
    [[nodiscard]] std::size_t span() const noexcept {
        return (records->compact != nullptr) ? records->compact[index].link_
                                             : records->wide[index].link_;
    }

    /** The next sibling, or the end of the parent. */
    [[nodiscard]] node_ref next() const noexcept {
        return {.records = records, .index = index + span()};
    }

    /** The first child of a container. */
    [[nodiscard]] node_ref child() const noexcept {
        return {.records = records, .index = index + 1};
    }

    /** The marker. */
    [[nodiscard]] std::uint8_t marker() const noexcept {
        return std::to_integer<std::uint8_t>(records->source[begin()]);
    }

    /** The wire format; the index holds only validated markers. */
    [[nodiscard]] message_pack::format format() const noexcept {
        return static_cast<message_pack::format>(message_pack::detail::marker_table[marker()]);
    }

    /** Marker and fixed fields. */
    [[nodiscard]] byte_view head() const noexcept {
        return records->source.subspan(begin(), head_size(format()));
    }

    /** Equality within one table. */
    friend bool operator==(node_ref const&, node_ref const&) = default;
};

}  // namespace detail

/** A borrowed handle to one value of a validated document.

    The document, its record storage and the input must stay alive and
    unchanged while the handle is used; copying the handle copies only the
    reference. Accessors decode the value's own bytes on demand and never
    reparse the document. Every legal value is reachable, including map
    keys of any kind and str payloads that are not valid UTF-8.
*/
class value_view {
    friend class document_view;
    friend class array_view;
    friend class map_view;
    friend class detail::element_iterator;
    friend class detail::entry_iterator;
    friend class detail::preorder_iterator;

    detail::node_ref pos_;

    explicit value_view(detail::node_ref pos) noexcept : pos_(pos) {}

    static boost::system::error_code mismatch() noexcept {
        return make_error_code(errc::type_mismatch);
    }

    [[nodiscard]] std::uint64_t declared() const noexcept {
        auto const f = format();
        auto const& t = message_pack::detail::traits(f);
        if (t.length_bytes != 0u) {
            return message_pack::detail::load_be(pos_.head().data() + 1, t.length_bytes);
        }
        switch (f) {
            case message_pack::format::fixstr: return pos_.marker() & 0x1fu;
            case message_pack::format::fixarray:
            case message_pack::format::fixmap: return pos_.marker() & 0x0fu;
            default: return t.capacity;
        }
    }

public:
    /** The type of the value.
        @return One of the nine kinds.
    */
    [[nodiscard]] message_pack::kind kind() const noexcept { return kind_of(format()); }

    /** The exact wire format of the value's head.
        @return The format, which also tells a non-minimal width.
    */
    [[nodiscard]] message_pack::format format() const noexcept { return pos_.format(); }

    /** Check for nil.
        @return True for nil.
    */
    [[nodiscard]] bool is_nil() const noexcept { return kind() == message_pack::kind::nil; }

    /** Check for a boolean.
        @return True for true or false.
    */
    [[nodiscard]] bool is_boolean() const noexcept { return kind() == message_pack::kind::boolean; }

    /** Check for an integer.
        @return True for any integer format.
    */
    [[nodiscard]] bool is_integer() const noexcept { return kind() == message_pack::kind::integer; }

    /** Check for a float.
        @return True for float32 and float64.
    */
    [[nodiscard]] bool is_floating() const noexcept {
        return kind() == message_pack::kind::floating;
    }

    /** Check for text.
        @return True for the str family.
    */
    [[nodiscard]] bool is_str() const noexcept { return kind() == message_pack::kind::str; }

    /** Check for bytes.
        @return True for the bin family.
    */
    [[nodiscard]] bool is_bin() const noexcept { return kind() == message_pack::kind::bin; }

    /** Check for an extension.
        @return True for the ext family, timestamps included.
    */
    [[nodiscard]] bool is_ext() const noexcept { return kind() == message_pack::kind::ext; }

    /** Check for an array.
        @return True for the array family.
    */
    [[nodiscard]] bool is_array() const noexcept { return kind() == message_pack::kind::array; }

    /** Check for a map.
        @return True for the map family.
    */
    [[nodiscard]] bool is_map() const noexcept { return kind() == message_pack::kind::map; }

    /** Absolute offset of the first byte.
        @return The marker's offset in the input.
    */
    [[nodiscard]] std::size_t offset() const noexcept { return pos_.begin(); }

    /** Size of the original encoding, children included.
        @return Bytes from the marker to the end of the value.
    */
    [[nodiscard]] std::size_t encoded_size() const noexcept { return pos_.end() - pos_.begin(); }

    /** The exact original encoding, children included, never rebuilt.
        @return A span of the input, valid while the input lives.
    */
    [[nodiscard]] byte_view encoded_bytes() const noexcept {
        return pos_.records->source.subspan(pos_.begin(), encoded_size());
    }

    /** The declared size.
        @return Elements of an array, pairs of a map, payload bytes of a str,
        bin or ext, and zero for the other kinds.
    */
    [[nodiscard]] std::size_t size() const noexcept {
        auto const k = kind();
        if (k == message_pack::kind::array || k == message_pack::kind::map ||
            k == message_pack::kind::str || k == message_pack::kind::bin ||
            k == message_pack::kind::ext) {
            return static_cast<std::size_t>(declared());
        }
        return 0;
    }

    /** The data bytes of a str, bin or ext value, without head or type.
        @return The payload, or an empty span for the other kinds.
    */
    [[nodiscard]] byte_view payload() const noexcept {
        auto const k = kind();
        if (k != message_pack::kind::str && k != message_pack::kind::bin &&
            k != message_pack::kind::ext) {
            return {};
        }
        auto const head = head_size(format());
        return pos_.records->source.subspan(pos_.begin() + head, encoded_size() - head);
    }

    /** Read a boolean.
        @return The value, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<bool> as_bool() const noexcept {
        if (!is_boolean()) {
            return mismatch();
        }
        return format() == message_pack::format::bool_true;
    }

    /** Whether an integer is negative.
        @return True for a negative integer; false for every other value.
    */
    [[nodiscard]] bool is_negative() const noexcept {
        return is_integer() && message_pack::detail::decode_integer(format(), pos_.head()).negative;
    }

    /** Read an integer of any width into a machine type, checking its range.
        @tparam T Integral destination other than bool and character types.
        @return The value, type_mismatch, or integer_overflow.
    */
    template <integer_target T>
    [[nodiscard]] boost::system::result<T> as_integer() const noexcept {
        if (!is_integer()) {
            return mismatch();
        }
        auto const parts = message_pack::detail::decode_integer(format(), pos_.head());
        if (parts.negative) {
            auto const value = static_cast<std::int64_t>(parts.bits);
            if (!std::in_range<T>(value)) {
                return make_error_code(errc::integer_overflow);
            }
            return static_cast<T>(value);
        }
        if (!std::in_range<T>(parts.bits)) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(parts.bits);
    }

    /** Read a signed 64-bit integer.
        @return The value, type_mismatch, or integer_overflow above INT64_MAX.
    */
    [[nodiscard]] boost::system::result<std::int64_t> as_int64() const noexcept {
        return as_integer<std::int64_t>();
    }

    /** Read an unsigned 64-bit integer.
        @return The value, type_mismatch, or integer_overflow for a negative value.
    */
    [[nodiscard]] boost::system::result<std::uint64_t> as_uint64() const noexcept {
        return as_integer<std::uint64_t>();
    }

    /** Read the raw bits of a float and their width.
        @return Width and bits, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<float_bits> as_float_bits() const noexcept {
        if (!is_floating()) {
            return mismatch();
        }
        auto const head = pos_.head();
        return float_bits{
            .width = static_cast<std::uint8_t>(format() == message_pack::format::float32 ? 32 : 64),
            .bits = message_pack::detail::load_be(head.data() + 1, head.size() - 1),
        };
    }

    /** Read a float as a double, widening binary32 bit for bit.
        @return The value, a binary32 NaN keeping its sign, quiet bit and
        payload, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<double> as_double() const noexcept {
        auto const read = as_float_bits();
        if (!read) {
            return read.error();
        }
        auto const& bits = read.unsafe_value();
        if (bits.width == 32) {
            return std::bit_cast<double>(
                message_pack::detail::widen_binary32(static_cast<std::uint32_t>(bits.bits)));
        }
        return std::bit_cast<double>(bits.bits);
    }

    /** Read a float as binary32 without rounding.
        @return A float32 exactly; a float64 whose value binary32 represents
        exactly (a NaN only when its payload fits); otherwise unsupported_value,
        or type_mismatch for another kind.
    */
    [[nodiscard]] boost::system::result<float> as_float() const noexcept {
        auto const read = as_float_bits();
        if (!read) {
            return read.error();
        }
        auto const& bits = read.unsafe_value();
        if (bits.width == 32) {
            return std::bit_cast<float>(static_cast<std::uint32_t>(bits.bits));
        }
        std::uint32_t narrow = 0;
        if (!message_pack::detail::narrow_exactly(std::bit_cast<double>(bits.bits), narrow)) {
            return make_error_code(errc::unsupported_value);
        }
        return std::bit_cast<float>(narrow);
    }

    /** Borrow the bytes of a str without validating them.
        @return The bytes as characters, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<std::string_view> as_str() const noexcept {
        if (!is_str()) {
            return mismatch();
        }
        return as_text(payload());
    }

    /** Borrow a str that must be well-formed UTF-8.
        @return The text, type_mismatch, or invalid_utf8.
    */
    [[nodiscard]] boost::system::result<std::string_view> as_utf8() const noexcept {
        if (!is_str()) {
            return mismatch();
        }
        if (!message_pack::detail::valid_utf8(payload())) {
            return make_error_code(errc::invalid_utf8);
        }
        return as_text(payload());
    }

    /** Borrow the bytes of a bin.
        @return The bytes, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<byte_view> as_bin() const noexcept {
        if (!is_bin()) {
            return mismatch();
        }
        return payload();
    }

    /** Borrow an extension.
        @return Its signed type and data, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<extension> as_ext() const noexcept {
        if (!is_ext()) {
            return mismatch();
        }
        auto const head = pos_.head();
        return extension{
            .type = static_cast<std::int8_t>(std::to_integer<std::uint8_t>(head.back())),
            .data = payload(),
        };
    }

    /** Read a timestamp extension.
        @return The instant, type_mismatch for another value, or
        invalid_timestamp for a type -1 extension read under the opaque policy.
    */
    [[nodiscard]] boost::system::result<timestamp> as_timestamp() const noexcept {
        auto const read = as_ext();
        if (!read) {
            return read.error();
        }
        auto const& ext = read.unsafe_value();
        if (ext.type != timestamp_type) {
            return mismatch();
        }
        return decode_timestamp(ext.data);
    }

    /** View an array.
        @return The elements, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<array_view> as_array() const noexcept;

    /** View a map.
        @return The pairs, or type_mismatch.
    */
    [[nodiscard]] boost::system::result<map_view> as_map() const noexcept;

    /** An array element in time linear in its index.
        @param index Zero-based position.
        @return The element, type_mismatch, or index_out_of_range.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::size_t index) const noexcept;

    /** The value of the first str key with exactly these bytes.
        @param key Key bytes, embedded zeroes included.
        @return The value, type_mismatch, or key_not_found.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::string_view key) const noexcept;

    /** The value of the first str key given as a character array.
        @tparam N Array extent, including any terminator.
        @param key Key bytes; a final terminator is excluded.
        @return The value, type_mismatch, or key_not_found.
    */
    template <std::size_t N>
    // A string literal's array keeps its length, embedded zeroes included, in its type.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    [[nodiscard]] boost::system::result<value_view> at(char const (&key)[N]) const noexcept {
        return at(std::string_view(key, N - (key[N - 1] == '\0' ? 1 : 0)));
    }

    /** Every value inside this container in preorder, keys included, itself excluded.
        @return A borrowed forward range of handles, empty for a scalar.
    */
    [[nodiscard]] auto descendants() const noexcept;

    /** Whether two handles denote the same record of the same document.
        @return True for the same value.
    */
    friend bool operator==(value_view const&, value_view const&) = default;
};

namespace detail {

/** Steps from one sibling to the next, skipping subtrees in constant time. */
class element_iterator {
    node_ref pos_{};

public:
    /** Multipass forward iteration. */
    using iterator_concept = std::forward_iterator_tag;
    /** Legacy algorithms see a by-value input iterator. */
    using iterator_category = std::input_iterator_tag;
    /** Signed distance. */
    using difference_type = std::ptrdiff_t;
    /** A borrowed handle. */
    using value_type = value_view;
    /** Handles are returned by value. */
    using reference = value_view;

    /** A singular iterator. */
    element_iterator() = default;

    /** Point at a record.
        @param pos Position in a live table.
    */
    explicit element_iterator(node_ref pos) noexcept : pos_(pos) {}

    /** The current element.
        @return A handle.
    */
    [[nodiscard]] value_view operator*() const noexcept { return value_view(pos_); }

    /** Advance to the next sibling.
        @return This iterator.
    */
    element_iterator& operator++() noexcept {
        pos_ = pos_.next();
        return *this;
    }

    /** Advance, returning the old position.
        @return The previous iterator.
    */
    element_iterator operator++(int) noexcept {
        auto copy = *this;
        ++*this;
        return copy;
    }

    /** Compare positions.
        @return True at the same record.
    */
    friend bool operator==(element_iterator const&, element_iterator const&) = default;
};

/** Steps over key and value pairs. */
class entry_iterator {
    node_ref pos_{};

public:
    /** Multipass forward iteration. */
    using iterator_concept = std::forward_iterator_tag;
    /** Legacy algorithms see a by-value input iterator. */
    using iterator_category = std::input_iterator_tag;
    /** Signed distance. */
    using difference_type = std::ptrdiff_t;
    /** A key and its value. */
    using value_type = std::pair<value_view, value_view>;
    /** Pairs are returned by value. */
    using reference = value_type;

    /** A singular iterator. */
    entry_iterator() = default;

    /** Point at a key record.
        @param pos Position in a live table.
    */
    explicit entry_iterator(node_ref pos) noexcept : pos_(pos) {}

    /** The current pair.
        @return Key and value handles.
    */
    [[nodiscard]] value_type operator*() const noexcept {
        return {value_view(pos_), value_view(pos_.next())};
    }

    /** Advance to the next key.
        @return This iterator.
    */
    entry_iterator& operator++() noexcept {
        pos_ = pos_.next().next();
        return *this;
    }

    /** Advance, returning the old position.
        @return The previous iterator.
    */
    entry_iterator operator++(int) noexcept {
        auto copy = *this;
        ++*this;
        return copy;
    }

    /** Compare positions.
        @return True at the same record.
    */
    friend bool operator==(entry_iterator const&, entry_iterator const&) = default;
};

/** Steps over every record of a subtree in preorder. */
class preorder_iterator {
    node_ref pos_{};

public:
    /** Multipass forward iteration. */
    using iterator_concept = std::forward_iterator_tag;
    /** Legacy algorithms see a by-value input iterator. */
    using iterator_category = std::input_iterator_tag;
    /** Signed distance. */
    using difference_type = std::ptrdiff_t;
    /** A borrowed handle. */
    using value_type = value_view;
    /** Handles are returned by value. */
    using reference = value_view;

    /** A singular iterator. */
    preorder_iterator() = default;

    /** Point at a record.
        @param pos Position in a live table.
    */
    explicit preorder_iterator(node_ref pos) noexcept : pos_(pos) {}

    /** The current value.
        @return A handle.
    */
    [[nodiscard]] value_view operator*() const noexcept { return value_view(pos_); }

    /** Advance in preorder.
        @return This iterator.
    */
    preorder_iterator& operator++() noexcept {
        ++pos_.index;
        return *this;
    }

    /** Advance, returning the old position.
        @return The previous iterator.
    */
    preorder_iterator operator++(int) noexcept {
        auto copy = *this;
        ++*this;
        return copy;
    }

    /** Compare positions.
        @return True at the same record.
    */
    friend bool operator==(preorder_iterator const&, preorder_iterator const&) = default;
};

}  // namespace detail

/** The elements of an array: a borrowed forward range with constant-time size. */
class array_view : public std::ranges::view_base {
    friend class value_view;

    detail::node_ref pos_{};

    explicit array_view(detail::node_ref pos) noexcept : pos_(pos) {}

public:
    /** Forward iterator over element handles. */
    using iterator = detail::element_iterator;
    /** Read-only iterator. */
    using const_iterator = iterator;
    /** Element handle. */
    using value_type = value_view;

    /** An empty view, required by std::ranges::view. */
    array_view() = default;

    /** The first element.
        @return Begin iterator.
    */
    [[nodiscard]] iterator begin() const noexcept { return iterator(pos_.child()); }

    /** Past the last element.
        @return End iterator.
    */
    [[nodiscard]] iterator end() const noexcept { return iterator(pos_.next()); }

    /** Declared element count.
        @return Number of elements.
    */
    [[nodiscard]] std::size_t size() const noexcept { return value_view(pos_).size(); }

    /** Whether the array has no element.
        @return True when empty.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** An element in time linear in its index.
        @param index Zero-based position.
        @return The element, or index_out_of_range.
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

    /** The array itself as a value.
        @return Its handle.
    */
    [[nodiscard]] value_view value() const noexcept { return value_view(pos_); }
};

/** The pairs of a map in wire order: a borrowed forward range of key and value handles.

    Keys may be of any kind and may repeat; lookups return the first match.
*/
class map_view : public std::ranges::view_base {
    friend class value_view;

    detail::node_ref pos_{};

    explicit map_view(detail::node_ref pos) noexcept : pos_(pos) {}

public:
    /** Forward iterator over pairs. */
    using iterator = detail::entry_iterator;
    /** Read-only iterator. */
    using const_iterator = iterator;
    /** A key handle and a value handle. */
    using value_type = iterator::value_type;

    /** An empty view, required by std::ranges::view. */
    map_view() = default;

    /** The first pair.
        @return Begin iterator.
    */
    [[nodiscard]] iterator begin() const noexcept { return iterator(pos_.child()); }

    /** Past the last pair.
        @return End iterator.
    */
    [[nodiscard]] iterator end() const noexcept { return iterator(pos_.next()); }

    /** Declared pair count.
        @return Number of pairs.
    */
    [[nodiscard]] std::size_t size() const noexcept { return value_view(pos_).size(); }

    /** Whether the map has no pair.
        @return True when empty.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** The first pair whose key is a str with exactly these bytes.
        @param key Key bytes, embedded zeroes included.
        @return The pair, or end().
    */
    [[nodiscard]] iterator find(std::string_view key) const noexcept {
        for (auto it = begin(); it != end(); ++it) {
            auto const k = (*it).first;
            if (k.is_str() && as_text(k.payload()) == key) {
                return it;
            }
        }
        return end();
    }

    /** The first pair whose key has exactly this encoding.
        @param encoded A complete encoded key, such as another view's encoded_bytes().
        @return The pair, or end().
    */
    [[nodiscard]] iterator find_encoded(byte_view encoded) const noexcept {
        for (auto it = begin(); it != end(); ++it) {
            auto const k = (*it).first.encoded_bytes();
            if (as_text(k) == as_text(encoded)) {
                return it;
            }
        }
        return end();
    }

    /** The value of the first str key with exactly these bytes.
        @param key Key bytes.
        @return The value, or key_not_found.
    */
    [[nodiscard]] boost::system::result<value_view> at(std::string_view key) const noexcept {
        auto const it = find(key);
        if (it == end()) {
            return make_error_code(errc::key_not_found);
        }
        return (*it).second;
    }

    /** The map itself as a value.
        @return Its handle.
    */
    [[nodiscard]] value_view value() const noexcept { return value_view(pos_); }
};

inline boost::system::result<array_view> value_view::as_array() const noexcept {
    if (!is_array()) {
        return mismatch();
    }
    return array_view(pos_);
}

inline boost::system::result<map_view> value_view::as_map() const noexcept {
    if (!is_map()) {
        return mismatch();
    }
    return map_view(pos_);
}

inline boost::system::result<value_view> value_view::at(std::size_t index) const noexcept {
    auto const array = as_array();
    if (!array) {
        return array.error();
    }
    return array.unsafe_value().at(index);
}

inline boost::system::result<value_view> value_view::at(std::string_view key) const noexcept {
    auto const map = as_map();
    if (!map) {
        return map.error();
    }
    return map.unsafe_value().at(key);
}

inline auto value_view::descendants() const noexcept {
    return std::ranges::subrange<detail::preorder_iterator>(detail::preorder_iterator(pos_.child()),
                                                            detail::preorder_iterator(pos_.next()));
}

/** Every value inside a container in preorder, keys included, the container excluded.
    @param parent A value; a scalar has no descendant.
    @return A borrowed forward range of handles.
*/
[[nodiscard]] inline auto descendants(value_view parent) noexcept {
    return parent.descendants();
}

}  // namespace webcpp::data_formats::message_pack::views

// The standard lets a program specialize enable_borrowed_range for its own types, which the check
// of the std namespace cannot tell from a modification.
// NOLINTNEXTLINE(bugprone-std-namespace-modification,cert-dcl58-cpp)
namespace std::ranges {
/** Element handles stay valid after the range object is gone. */
template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::message_pack::views::array_view> =
    true;
/** Pair handles stay valid after the range object is gone. */
template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::message_pack::views::map_view> =
    true;
}  // namespace std::ranges

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_VIEWS_VALUE_HPP
