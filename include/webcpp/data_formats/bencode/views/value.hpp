// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_VIEWS_VALUE_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_VIEWS_VALUE_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <boost/assert.hpp>
#include <boost/charconv/from_chars.hpp>
#include <boost/system/result.hpp>
#include <webcpp/data_formats/bencode/diagnostic.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::bencode::views {

class document_view;
class array_view;
class object_view;

namespace detail {
/** Offset reserved for the absence of an irregular source byte or a parent. */
inline constexpr std::size_t absent = static_cast<std::size_t>(-1);

template <class>
struct index_builder;
struct position;

/** One index slot. The builder chooses a word width before reading the first byte.
 @tparam Word Unsigned storage type for byte offsets and links.
*/
template <class Word>
class record {
    template <class>
    friend struct index_builder;
    friend struct position;

    Word begin_{};
    Word end_{};
    // Containers need a child count. Scalars need the payload offset instead.
    Word body_{};
    // Upper bits hold a one-based parent while open and the subtree size on close.
    // Low bits hold the wire kind and a flag for object keys.
    Word link_{};
    Word warning_{};

public:
    /** Reserves an unused slot without retaining a source. */
    record() = default;
};

/** Compact strict slot for documents up to 64 MiB.

 The first two words hold a 26-bit start and a 27-bit exclusive end. The
 third holds a 21-bit jump (parent while open) and three tag bits. Their
 spare high bits hold a 19-bit child count, split across 6, 5 and 8 bits.
 A scalar needs only the first six spare bits for its header length.
*/
class strict_record {
    template <class>
    friend struct index_builder;
    friend struct position;

    std::uint32_t begin_{};
    std::uint32_t end_{};
    std::uint32_t link_{};

public:
    /** Maximum input byte count, including the last delimiter. */
    static constexpr std::uint32_t input_limit = 1U << 26U;
    /** Greatest one-based parent or subtree jump. */
    static constexpr std::uint32_t token_limit = (1U << 21U) - 1;
    /** Greatest representable array length or pair count. */
    static constexpr std::uint32_t count_limit = (1U << 19U) - 1;
    /** Mask for the tagged link without the high count bits. */
    static constexpr std::uint32_t link_mask = (1U << 24U) - 1;
};

static_assert(sizeof(strict_record) == 12);

/** Compact slot for bounded input and token counts. */
using small_record = record<std::uint32_t>;
}  // namespace detail

/** Caller storage for one value or object key.

 One slot always covers
 the full native offset range. Reuse invalidates earlier descriptors.
*/
using index_record = detail::record<std::size_t>;

namespace detail {

/** Stable table shared by the document's handles. Exactly one pointer is active. */
struct table {
    /** Validated, immutable input bytes. */
    byte_view source;
    /** First strict record, if active. */
    strict_record const* packed{};
    /** First compact record, if active. */
    small_record const* small{};
    /** First native-width record, if active. */
    index_record const* wide{};
};

/** A cursor borrows the source and records through its live document. */
struct position {
    /** Table held by the live document. */
    table const* records{};
    /** Current record number. */
    std::size_t current{};

    /** Tagged subtree size for a completed record. */
    [[nodiscard]] std::size_t link() const noexcept {
        if (records->packed != nullptr) {
            return records->packed[current].link_ & strict_record::link_mask;
        }
        return records->small != nullptr ? records->small[current].link_
                                         : records->wide[current].link_;
    }

    /** The position following this subtree. */
    [[nodiscard]] position next() const noexcept {
        return {.records = records, .current = current + (link() >> 3U)};
    }

    /** The next record in preorder. */
    [[nodiscard]] position step() const noexcept {
        return {.records = records, .current = current + 1};
    }

    /** Whether the current record describes a key. */
    [[nodiscard]] bool key() const noexcept { return (link() & 4U) != 0; }

    /** Direct child or pair count of a container. */
    [[nodiscard]] std::size_t count() const noexcept {
        if (records->packed != nullptr) {
            auto const& r = records->packed[current];
            return (r.begin_ >> 26U) | ((r.end_ >> 27U) << 6U) | ((r.link_ >> 24U) << 11U);
        }
        return records->small != nullptr ? records->small[current].body_
                                         : records->wide[current].body_;
    }

    /** Wire type of this node. */
    [[nodiscard]] bencode::kind type() const noexcept {
        return static_cast<bencode::kind>(link() & 3U);
    }

    /** First encoded byte. */
    [[nodiscard]] std::size_t start() const noexcept {
        if (records->packed != nullptr) {
            return records->packed[current].begin_ & (strict_record::input_limit - 1);
        }
        return records->small != nullptr ? records->small[current].begin_
                                         : records->wide[current].begin_;
    }

    /** End of the original encoding. */
    [[nodiscard]] std::size_t end() const noexcept {
        if (records->packed != nullptr) {
            return records->packed[current].end_ & ((1U << 27U) - 1);
        }
        return records->small != nullptr ? records->small[current].end_
                                         : records->wide[current].end_;
    }

    /** First non-minimal length marker, or the native sentinel. */
    [[nodiscard]] std::size_t warning() const noexcept {
        if (records->packed != nullptr) {
            return absent;
        }
        if (records->small != nullptr) {
            auto const w = records->small[current].warning_;
            return w == UINT32_MAX ? absent : w;
        }
        return records->wide[current].warning_;
    }

    /** First payload byte of a byte string or an integer. */
    [[nodiscard]] std::size_t payload_start() const noexcept {
        if (records->packed != nullptr) {
            return start() + (records->packed[current].begin_ >> 26U);
        }
        return records->small != nullptr ? records->small[current].body_
                                         : records->wide[current].body_;
    }

    /** A byte string's payload or the signed decimal inside an integer. */
    [[nodiscard]] byte_view payload() const noexcept {
        auto const k = type();
        if (k != kind::integer && k != kind::byte_string) {
            return {};
        }
        auto const offset = payload_start();
        return records->source.subspan(offset, end() - offset - (k == kind::integer ? 1 : 0));
    }
};

/** Common constant-time source inspection for typed and untyped handles. */
class node {
protected:
    /** Position in the checked source and table. */
    position pos;

    /** Binds a position published by the index builder. */
    explicit node(position at) noexcept : pos(at) {}

    /** Assigns a handle without permitting cross-kind assignment via this base. */
    node& operator=(node const&) = default;
    /** Copies the reference to the same source and table. */
    node(node const&) = default;

public:
    /** Returns the first byte including the marker or length.
     @return The absolute byte offset.
    */
    [[nodiscard]] byte_offset source_offset() const noexcept { return byte_offset{pos.start()}; }

    /** Locates the item in the original input.
     @return The half-open interval including both container delimiters.
    */
    [[nodiscard]] bencode::source_range source_range() const noexcept {
        return {.begin = source_offset(), .end = byte_offset{pos.end()}};
    }

    /** Measures the original item.
     @return The original byte count, including non-minimal prefixes.
    */
    [[nodiscard]] std::size_t encoded_size() const noexcept { return pos.end() - pos.start(); }

    /** Borrows the original encoding without rebuilding the item.
     @return A span that depends only on the source once extracted.
    */
    [[nodiscard]] byte_view encoded_bytes() const noexcept {
        return pos.records->source.subspan(pos.start(), encoded_size());
    }

    /** Reports whether the entire subtree passed the canonical profile.
     @return True if no irregular length occurs in the subtree.
    */
    [[nodiscard]] bool is_canonical() const noexcept { return pos.warning() == absent; }

    /** Reports the first non-minimal length anywhere inside this item.
     @return Its absolute first byte, or no offset for a canonical item.
    */
    [[nodiscard]] std::optional<byte_offset> first_noncanonical() const noexcept {
        if (is_canonical()) {
            return std::nullopt;
        }
        return byte_offset{pos.warning()};
    }
};

/** Iteration policies over an index in preorder. */
enum class traversal {
    /** One value per direct child, skipping object keys. */
    children,
    /** One key-value pair per member. */
    pairs,
    /** Every descendant except object keys. */
    descendants,
};
template <traversal>
class cursor;
class traversal_range;
}  // namespace detail

/** A read-only value borrowing a checked index and immutable byte range.

 The document, backing records and original bytes must remain alive and stable.
 Copying the handle leaves those ownership obligations unchanged.
*/
class value_view : public detail::node {
    friend class document_view;
    friend class detail::traversal_range;
    template <detail::traversal>
    friend class detail::cursor;

    explicit value_view(detail::position at) noexcept : node(at) {}

public:
    /** Identifies this value.
     @return One of the four wire kinds.
    */
    [[nodiscard]] bencode::kind kind() const noexcept { return pos.type(); }

    /** Checks for an integer.
     @return True for an integer.
    */
    [[nodiscard]] bool is_integer() const noexcept { return kind() == kind::integer; }

    /** Checks for bytes.
     @return True for a byte string.
    */
    [[nodiscard]] bool is_byte_string() const noexcept { return kind() == kind::byte_string; }

    /** Checks for a sequence.
     @return True for an array.
    */
    [[nodiscard]] bool is_array() const noexcept { return kind() == kind::array; }

    /** Checks for key-value pairs.
     @return True for an object.
    */
    [[nodiscard]] bool is_object() const noexcept { return kind() == kind::object; }

    /** Extracts scalar content.
     @return Signed decimal, raw bytes or an empty span for either container.
    */
    [[nodiscard]] byte_view payload_bytes() const noexcept { return pos.payload(); }

    /** Borrow the signed decimal in constant time without either wire marker.
        @pre is_integer() is true.
        @return A view of the original bytes. The text remains valid after
        the index is destroyed if the input remains alive and unchanged.
    */
    [[nodiscard]] std::string_view get_integer() const noexcept {
        BOOST_ASSERT(is_integer());
        return as_text(pos.payload());
    }

    /** Convert the entire integer to T without allocating or changing the view.
        @tparam T Target integer type.
        @return The exact value, type_mismatch for a non-integer, or
        integer_overflow if T cannot represent the sign or magnitude.
        @par Complexity
        At most linear in the number of digits, with constant extra space.
    */
    template <integer_target T>
    [[nodiscard]] boost::system::result<T> try_to_number() const noexcept {
        if (!is_integer()) {
            return make_error_code(errc::type_mismatch);
        }
        auto const digits = get_integer();
        if constexpr (std::unsigned_integral<T>) {
            if (digits.front() == '-') {
                return make_error_code(errc::integer_overflow);
            }
        }
        T value{};
        auto const* const end = digits.data() + digits.size();
        auto const r =
            boost::charconv::from_chars(digits.data(), digits.data() + digits.size(), value, 10);
        if (r.ec == std::errc::result_out_of_range) {
            return make_error_code(errc::integer_overflow);
        }
        if (r.ec != std::errc{} || r.ptr != end) {
            return make_error_code(errc::type_mismatch);
        }
        return value;
    }

#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    /** Convert the complete decimal spelling to an exact integer.
        @tparam T Target integer type.
        @return The original integer represented exactly as T.
        @par Exceptions
        Throws `boost::system::system_error` on a type mismatch or overflow.
        @par Complexity
        At most linear in the number of digits, with constant extra space.
    */
    template <integer_target T>
    [[nodiscard]] T to_number() const {
        return try_to_number<T>().value();
    }
#endif

    /** Borrows a validated byte string.
     @return The byte range or type_mismatch.
    */
    [[nodiscard]] result<byte_view> try_as_byte_string() const noexcept;
    /** Borrows a validated sequence.
     @return The array range or type_mismatch.
    */
    [[nodiscard]] result<array_view> try_as_array() const noexcept;
    /** Borrows validated object entries.
     @return The object range or type_mismatch.
    */
    [[nodiscard]] result<object_view> try_as_object() const noexcept;
    /** Looks up an array element in linear time in its position.
     @param index Zero-based sibling position.
     @return The child or a type or index error.
    */
    [[nodiscard]] result<value_view> at(std::size_t index) const noexcept;
    /** Looks up an exact binary key.
     @param key Key payload.
     @return The associated child or a type or lookup error.
    */
    [[nodiscard]] result<value_view> at(byte_view key) const noexcept;

    /** Looks up a key without decoding its contents.
     @param key Key bytes with an explicit length.
     @return The associated child or a type or lookup error.
    */
    [[nodiscard]] result<value_view> at(std::string_view key) const noexcept {
        return at(as_bytes(key));
    }

    /** Looks up a character array key while retaining embedded NULs.
     @tparam N Array extent.
     @param key Binary bytes including an optional final terminator.
     @return The associated child or a lookup error.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): a string literal keeps its length in its type
    [[nodiscard]] result<value_view> at(char const (&key)[N]) const noexcept {
        return at(as_bytes(key));
    }
};

inline result<byte_view> value_view::try_as_byte_string() const noexcept {
    if (!is_byte_string()) {
        return fail(errc::type_mismatch, pos.start(), stage::index);
    }
    return pos.payload();
}

namespace detail {
/** A multipass token cursor returning stable descriptors by value. */
template <traversal mode>
class cursor {
    /** Position in the preorder table. */
    position pos_{};
    /** End of this range, used to stop before a parent's next key. */
    std::size_t end_{};

    /** Keys participate in pairs but never appear as independent values. */
    void skip_key() noexcept {
        if constexpr (mode != traversal::pairs) {
            if (pos_.current != end_ && pos_.key()) {
                pos_ = pos_.step();
            }
        }
    }

public:
    /** The iterator models `std::forward_iterator` and yields values. */
    using iterator_concept = std::forward_iterator_tag;
    /** Legacy algorithms see a by-value input iterator. */
    using iterator_category = std::input_iterator_tag;
    /** Signed distance type. */
    using difference_type = std::ptrdiff_t;
    /** Single values or typed object entries. */
    using value_type =
        std::conditional_t<mode == traversal::pairs, std::pair<byte_view, value_view>, value_view>;
    /** Copies of lightweight descriptors. */
    using reference = value_type;
    /** No address of a temporary descriptor is exposed. */
    using pointer = void;

    /** Creates a singular iterator. */
    cursor() = default;

    /** Enters an already validated interval. */
    cursor(position pos, std::size_t end) noexcept : pos_(pos), end_(end) { skip_key(); }

    /** Inspect the current key including its exact length prefix and offsets.
        The iterator must point to an object member.
    */
    [[nodiscard]] value_view key_node() const noexcept
        requires(mode == traversal::pairs)
    {
        return value_view{pos_};
    }

    /** Returns the current descriptor without reading descendants. */
    [[nodiscard]] reference operator*() const noexcept {
        if constexpr (mode == traversal::pairs) {
            return {pos_.payload(), value_view{pos_.step()}};
        } else {
            return value_view{pos_};
        }
    }

    /** Compares positions in the same index and range. */
    friend bool operator==(cursor const& a, cursor const& b) noexcept {
        return a.pos_.records == b.pos_.records && a.pos_.current == b.pos_.current &&
               a.end_ == b.end_;
    }

    /** Advances by one value, skipping nested data in constant time. */
    cursor& operator++() noexcept {
        if constexpr (mode == traversal::pairs) {
            pos_ = pos_.step().next();
        } else if constexpr (mode == traversal::descendants) {
            pos_ = pos_.step();
        } else {
            pos_ = pos_.next();
        }
        skip_key();
        return *this;
    }

    /** Copies the old cursor before advancing. */
    cursor operator++(int) noexcept {
        auto copy = *this;
        ++*this;
        return copy;
    }
};
}  // namespace detail

/** A forward range of direct children with constant-time size and advancement. */
class array_view : public detail::node, public std::ranges::view_base {
    friend class value_view;

    explicit array_view(detail::position at) noexcept : node(at) {}

public:
    /** Independent forward cursor over elements. */
    using iterator = detail::cursor<detail::traversal::children>;
    /** Read-only cursor. */
    using const_iterator = iterator;
    /** The borrowed value descriptor returned on dereference. */
    using value_type = value_view;

    /** Returns a cursor to the first child.
     @return Begin position, equal to end for an empty array.
    */
    [[nodiscard]] iterator begin() const noexcept { return {pos.step(), pos.next().current}; }

    /** Returns the first position beyond the array.
     @return Past-the-end cursor.
    */
    [[nodiscard]] iterator end() const noexcept { return {pos.next(), pos.next().current}; }

    /** Counts immediate children.
     @return The parsed array length.
    */
    [[nodiscard]] std::size_t size() const noexcept { return pos.count(); }

    /** Checks whether the array has any elements.
     @return True for an empty array.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** Locates an element in linear time in its index.
     @param index Zero-based index.
     @return The child, or index_out_of_range.
    */
    [[nodiscard]] result<value_view> at(std::size_t index) const noexcept {
        if (index >= size()) {
            return fail(errc::index_out_of_range, pos.start(), stage::index);
        }
        auto cursor = begin();
        for (std::size_t i = 0; i < index; ++i) {
            ++cursor;
        }
        return *cursor;
    }
};

/** A forward range yielding key and child descriptors together. */
class object_view : public detail::node, public std::ranges::view_base {
    friend class value_view;

    explicit object_view(detail::position at) noexcept : node(at) {}

public:
    /** Non-owning binary key. */
    using key_type = byte_view;
    /** Non-owning member value. */
    using mapped_type = value_view;
    /** Independent forward cursor over pairs. */
    using iterator = detail::cursor<detail::traversal::pairs>;
    /** Read-only cursor. */
    using const_iterator = iterator;
    /** An entry, returned by value. */
    using value_type = iterator::value_type;

    /** Starts iteration.
     @return The first entry, or end if empty.
    */
    [[nodiscard]] iterator begin() const noexcept { return {pos.step(), pos.next().current}; }

    /** Ends iteration.
     @return Past-the-end cursor.
    */
    [[nodiscard]] iterator end() const noexcept { return {pos.next(), pos.next().current}; }

    /** Counts members.
     @return The validated number of pairs.
    */
    [[nodiscard]] std::size_t size() const noexcept { return pos.count(); }

    /** Checks whether the object has members.
     @return True for an empty object.
    */
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    /** Looks up a key in at most one pass over immediate members.
     @param key Arbitrary payload bytes, including embedded zeroes.
     @return The cursor to this key, or end if absent.
    */
    [[nodiscard]] iterator find(byte_view key) const noexcept {
        for (auto it = begin(); it != end(); ++it) {
            auto const current = (*it).first;
            if (byte_less{}(current, key)) {
                continue;
            }
            if (byte_less{}(key, current)) {
                break;
            }
            return it;
        }
        return end();
    }

    /** Finds an explicitly sized key.
     @param key Binary key data, including any NULs within the supplied extent.
     @return A matching cursor or the end cursor.
    */
    [[nodiscard]] iterator find(std::string_view key) const noexcept { return find(as_bytes(key)); }

    /** Finds a character array key with an optional final terminator.
     @tparam N Array extent.
     @param key Binary bytes with any embedded NULs preserved.
     @return A matching cursor or the end cursor.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): a string literal keeps its length in its type
    [[nodiscard]] iterator find(char const (&key)[N]) const noexcept {
        return find(as_bytes(key));
    }

    /** Looks up a binary key.
     @param key Unencoded key bytes.
     @return The associated value, or key_not_found.
    */
    [[nodiscard]] result<value_view> at(byte_view key) const noexcept {
        auto const cursor = find(key);
        if (cursor == end()) {
            return fail(errc::key_not_found, pos.start(), stage::index);
        }
        return (*cursor).second;
    }

    /** Looks up an explicitly sized key.
     @param key Unencoded key bytes.
     @return The associated value, or key_not_found.
    */
    [[nodiscard]] result<value_view> at(std::string_view key) const noexcept {
        return at(as_bytes(key));
    }

    /** Looks up a character array key while retaining embedded NULs.
     @tparam N Array extent.
     @param key Binary bytes including an optional final terminator.
     @return The associated child or a lookup error.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): a string literal keeps its length in its type
    [[nodiscard]] result<value_view> at(char const (&key)[N]) const noexcept {
        return at(as_bytes(key));
    }
};

inline result<array_view> value_view::try_as_array() const noexcept {
    if (!is_array()) {
        return fail(errc::type_mismatch, pos.start(), stage::index);
    }
    return array_view{pos};
}

inline result<object_view> value_view::try_as_object() const noexcept {
    if (!is_object()) {
        return fail(errc::type_mismatch, pos.start(), stage::index);
    }
    return object_view{pos};
}

inline result<value_view> value_view::at(std::size_t index) const noexcept {
    auto range = try_as_array();
    if (!range) {
        return range.error();
    }
    return range.unsafe_value().at(index);
}

inline result<value_view> value_view::at(byte_view key) const noexcept {
    auto range = try_as_object();
    if (!range) {
        return range.error();
    }
    return range.unsafe_value().at(key);
}

}  // namespace webcpp::data_formats::bencode::views

// The standard explicitly permits enable_borrowed_range specializations for
// program-defined types.
// NOLINTNEXTLINE(bugprone-std-namespace-modification,cert-dcl58-cpp)
namespace std::ranges {

template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::bencode::views::array_view> =
    true;
template <>
inline constexpr bool enable_borrowed_range<webcpp::data_formats::bencode::views::object_view> =
    true;
}  // namespace std::ranges

#endif  // WEBCPP_DATA_FORMATS_BENCODE_VIEWS_VALUE_HPP
