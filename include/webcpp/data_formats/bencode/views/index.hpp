// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_VIEWS_INDEX_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_VIEWS_INDEX_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/validate.hpp>
#include <webcpp/data_formats/bencode/views/value.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace webcpp::data_formats::bencode::views {

/** A move-only owner of an index or a binding to caller-owned index storage.

 The immutable input bytes and any caller-provided memory must outlive use of
 this document. Moving or destroying the document invalidates child handles and
 iterators. Keep the result of parse_view or inspect_view alive when borrowing
 a root through its arrow operator. Spans extracted earlier still refer directly
 to the original bytes.
*/
class document_view {
    template <class>
    friend struct detail::index_builder;
    detail::table table_;
    std::size_t used_;
    // The vector's address can change on publication, but its elements stay put.
    using storage =
        std::variant<std::monostate, std::pmr::vector<detail::strict_record>,
                     std::pmr::vector<detail::small_record>, std::pmr::vector<index_record>>;
    storage owned_;

    document_view(byte_view input, index_record const* fixed, std::size_t used)
        : table_{.source = input, .packed = nullptr, .small = nullptr, .wide = fixed},
          used_(used) {}

    // The last two alternatives may coincide on a 32-bit platform.
    template <class Slot>
    static consteval std::size_t storage_alternative() {
        if constexpr (std::same_as<Slot, detail::strict_record>) {
            return 1;
        } else if constexpr (std::same_as<Slot, detail::small_record>) {
            return 2;
        } else {
            return 3;
        }
    }

    template <class Slot>
    static constexpr std::size_t storage_index = storage_alternative<Slot>();

    template <class Slot>
    document_view(byte_view input, std::pmr::vector<Slot>&& records)
        : table_{.source = input},
          used_(records.size()),
          owned_(std::in_place_index<storage_index<Slot>>, std::move(records)) {
        auto const* data = std::get<storage_index<Slot>>(owned_).data();
        if constexpr (std::same_as<Slot, detail::strict_record>) {
            table_.packed = data;
        } else if constexpr (std::same_as<Slot, detail::small_record>) {
            table_.small = data;
        } else {
            table_.wide = data;
        }
    }

public:
    /** Transfers the index without copying source bytes.
     @param other Document to transfer.
     @post Only the destination may be used for navigation.
    */
    document_view(document_view&& other) noexcept = default;
    /** Views cannot implicitly copy the entire index.
     @param other Document that would be copied.
    */
    document_view(document_view const& other) = delete;

    /** Borrows the complete validated root.
     @pre This document has not been moved from.
     @return A handle valid while this document and its storage stay in place.
    */
    [[nodiscard]] value_view root() const& noexcept {
        return value_view{{.records = &table_, .current = 0}};
    }

    /** A temporary document cannot lend a reference to its index. */
    [[nodiscard]] value_view root() const&& = delete;

    /** Measures the index without counting spare capacity.
     @return One record for each value and each key.
    */
    [[nodiscard]] std::size_t token_count() const noexcept { return used_; }
};

namespace detail {

/** Mutable caller storage with a stable lifetime. */
template <class I>
concept index_buffer =
    std::constructible_from<std::span<index_record>, I> && std::ranges::borrowed_range<I>;

/** Deduction leaves an untyped {} to the parse_options overload. */
template <class P>
concept index_resource = (std::is_pointer_v<P> || std::is_null_pointer_v<P>) &&
                         std::convertible_to<P, std::pmr::memory_resource*>;

/** Shared event consumer for both owning and fixed-capacity index storage.
 @tparam Slot Record format selected before parsing the first byte.
*/
template <class Slot>
struct index_builder {
    /** Word used by this record format. */
    using word = decltype(Slot::begin_);
    /** Growable storage, disengaged for caller-owned records. */
    std::optional<std::pmr::vector<Slot>> owned;
    /** Current storage, refreshed after every growth. */
    std::span<Slot> slots;
    /** Number of initialized records. */
    std::size_t used{};
    /** One-based parent link, zero at the document boundary. */
    std::size_t top{};
    /** Bounded first allocation for a container. */
    std::size_t initial{};
    /** Upper bound on requested capacity, including partially parsed tokens. */
    std::size_t max_slots{};

    /** A complete strict scalar can be published without growing the vector. */
    [[nodiscard]] bool has_room() const noexcept
        requires std::same_as<Slot, strict_record>
    {
        // build() engages the vector of every strict table.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return used < owned->capacity();
    }

    /** Write the final one-slot jump without changing the open parent.
        @pre has_room() and a validated scalar within the compact input limits.
    */
    void scalar(std::size_t begin, std::size_t payload, std::size_t end, kind type, bool key)
        requires std::same_as<Slot, strict_record>
    {
        // build() engages the vector of every strict table.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        auto& records = *owned;
        auto& r = records.emplace_back();
        r.begin_ = static_cast<word>(begin | ((payload - begin) << 26U));
        r.end_ = static_cast<word>(end);
        r.link_ = (1U << 3U) | (key ? 4U : 0U) | static_cast<word>(type);
        ++used;
        slots = records;
    }

    /** Replaces a temporary parent link with a forward jump at completion. */
    void close(event const& e) noexcept {
        auto& r = slots[top - 1];
        auto const parent = r.link_ >> 3U;
        r.link_ = static_cast<word>(((used - (top - 1)) << 3U) | (r.link_ & 7U));
        r.end_ = static_cast<word>(e.end);
        bool const container =
            e.type == event_kind::array_end || e.type == event_kind::dictionary_end;
        if constexpr (std::same_as<Slot, strict_record>) {
            if (container) {
                auto const count = static_cast<word>(e.count);
                r.begin_ |= (count & 63U) << 26U;
                r.end_ |= ((count >> 6U) & 31U) << 27U;
                r.link_ |= (count >> 11U) << 24U;
            }
        } else {
            if (container) {
                r.body_ = static_cast<word>(e.count);
            }
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            constexpr auto none = (std::numeric_limits<word>::max)();
            if (parent && r.warning_ != none && slots[parent - 1].warning_ == none) {
                slots[parent - 1].warning_ = r.warning_;
            }
        }
        top = parent;
    }

    /** Acquires a slot before consuming a new value or key. */
    errc open(event const& e, bencode::kind type) {
        if (owned) {
            if (used == owned->capacity()) {
                if (used >= max_slots) {
                    return errc::size_limit_exceeded;
                }
                // Keep geometric growth inside the slot budget, even when the
                // last increment is smaller than a doubling. Scalar roots need
                // exactly one record regardless of their payload length.
                auto const first = type == kind::array || type == kind::object ? initial : 1;
                owned->reserve(used != 0 ? used + (std::min)(used, max_slots - used) : first);
            }
            owned->emplace_back();
            slots = *owned;
        } else if (used == slots.size()) {
            return errc::workspace_exhausted;
        }
        auto& r = slots[used++];
        auto const key = e.type == event_kind::key;
        r.link_ = static_cast<word>((top << 3U) | (key ? 4U : 0U) | static_cast<unsigned>(type));
        r.begin_ = static_cast<word>(e.begin);
        if constexpr (std::same_as<Slot, strict_record>) {
            // A strict decimal header contains at most 20 digits and a colon
            // on the supported targets. Container events have no payload.
            if (e.payload != 0) {
                r.begin_ |= static_cast<word>(e.payload - e.begin) << 26U;
            }
        } else {
            r.body_ = static_cast<word>(e.payload);
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            r.warning_ = e.nonminimal ? r.begin_ : (std::numeric_limits<word>::max)();
        }
        top = used;
        if (key) {
            close(e);
        }
        return errc::success;
    }

    /** Publishes only a complete index for one entire document.

     A null resource keeps the caller's slots. Otherwise the records grow in a
     vector over the resource, created here: the checked iterators of MSVC's
     debug library make a standard container allocate through its resource
     when it is built, so an exhausted resource can fail before the first record.
    */
    result<document_view> build(byte_view input, parse_options options,
                                std::optional<parser_workspace> work,
                                std::pmr::memory_resource* resource) {
        if (resource != nullptr) {
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
            try {
#endif
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
                bencode::detail::probe_proxy(resource);
#endif
                owned.emplace(resource);
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
            } catch (std::bad_alloc const&) {
                return fail(errc::allocation_failure, 0, stage::index);
            }
#endif
            // A complete token costs at least two bytes, but a truncated
            // container can open one slot per byte before the reader fails.
            auto const bytes = (std::min)(input.size(), options.limits.max_document_size);
            max_slots = (std::min)({bytes, options.limits.max_tokens, owned->max_size()});
            auto const hint = options.initial_index_capacity;
            initial = hint != 0 ? (std::min)(hint, max_slots)
                                : (std::min)({std::size_t{16}, bytes / 2, max_slots});
            if (initial == 0 && max_slots != 0) {
                initial = 1;
            }
        }
        auto status = bencode::detail::read_index(*this, input, options, work);
        if (!status) {
            auto error = status.error();
            if (error.code == errc::allocation_failure) {
                error.where = stage::index;
            }
            return error;
        }
        if (status->status != parse_status::item_complete || top != 0 || used == 0 ||
            status->consumed != input.size()) {
            return fail(errc::invalid_state, status->consumed, stage::index);
        }
        if constexpr (std::same_as<Slot, index_record>) {
            if (!owned) {
                return document_view{input, slots.data(), used};
            }
        }
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        try {
#endif
            // The vector moves into the document, then into the result.
            bencode::detail::probe_proxy(resource);
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
            document_view document{input, std::move(*owned)};
            bencode::detail::probe_proxy(resource);
            return document;
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            auto error = fail(errc::allocation_failure, status->consumed, stage::index);
            error.consumed = status->consumed;
            return error;
        }
#endif
#else
        // The vector is engaged for every table that does not use the caller's slots.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return document_view{input, std::move(*owned)};
#endif
    }
};

/** Selects the word width once, without narrowing any byte or token offset. */
inline result<document_view> build_index(byte_view input, parse_options options,
                                         std::span<index_record> fixed,
                                         std::pmr::memory_resource* resource,
                                         std::optional<parser_workspace> work) {
    static_assert(static_cast<unsigned>(kind::object) <= 3);
    // Full-width tables cannot have more slots than SIZE_MAX / sizeof(record).
    static_assert(sizeof(index_record) >= 8);
    auto const& bounds = options.limits;
    // An element or member occupies at least one token. A loose limit on
    // container size cannot force a wide table for a small document.
    auto const bytes = (std::min)(input.size(), bounds.max_document_size);
    auto const tokens = (std::min)(bytes, bounds.max_tokens);
    auto const count =
        (std::min)(tokens, (std::max)(bounds.max_array_elements, bounds.max_dictionary_entries));
    if (resource != nullptr && options.policy == parsing_mode::strict &&
        bytes <= strict_record::input_limit && tokens <= strict_record::token_limit &&
        count <= strict_record::count_limit) {
        return index_builder<strict_record>{}.build(input, options, work, resource);
    }
    if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t)) {
        // Each token consumes at least one byte, even on a truncated input.
        // The all-ones warning sentinel cannot be a first byte of an item.
        if (resource != nullptr && bytes <= UINT32_MAX && tokens <= (UINT32_MAX >> 3U)) {
            return index_builder<small_record>{}.build(input, options, work, resource);
        }
    }
    index_builder<index_record> builder;
    if (resource == nullptr) {
        builder.slots = fixed;
    }
    return builder.build(input, options, work, resource);
}
}  // namespace detail

/** Indexes one complete strict document while borrowing its immutable bytes.

 Logical limits bound the requested index capacity. Growth may temporarily
 retain an older allocation. For an exact storage budget use the overload
 taking a caller-owned span of records.
 @tparam R Contiguous, sized range of bytes with a stable lifetime.
 @param input Original buffer, kept alive by the caller.
 @param options Logical limits with strict whole-document settings required.
 @param resource Borrowed resource that must outlive the growable index.
 @param work Optional parser frames, otherwise 64 local frames.
 @return The complete index or a located diagnostic.
*/
template <stable_byte_range R>
[[nodiscard]] result<document_view> parse_view(
    R&& input, parse_options options = parse_options(),
    std::pmr::memory_resource* resource = std::pmr::get_default_resource(),
    std::optional<parser_workspace> work = {}) {
    if (!resource) {
        return fail(errc::invalid_argument, 0, stage::index);
    }
    if (options.mode != framing::document || options.policy != parsing_mode::strict) {
        return fail(errc::invalid_argument, 0, stage::index);
    }
    return detail::build_index(byte_view{input}, options, {}, resource, work);
}

/** Indexes a strict document with default limits and a borrowed PMR resource.
 @tparam R Stable, contiguous range of bytes.
 @tparam P Pointer convertible to a mutable standard memory resource or nullptr.
 @param input Original immutable bytes kept alive by the caller.
 @param resource Resource kept alive through destruction of the returned document.
 @return A complete index or a diagnostic. A null pointer yields invalid_argument.
*/
template <stable_byte_range R, detail::index_resource P>
[[nodiscard]] result<document_view> parse_view(R&& input, P resource) {
    return parse_view(std::forward<R>(input), parse_options(), resource);
}

/** Checks and indexes one strict document using only caller and local storage.

 @tparam R Stable, contiguous range of bytes.
 @tparam I Mutable, stable record range.
 @param input Original immutable buffer.
 @param index Exclusive storage, disjoint from the source and parser frames.
 @param options Logical limits with strict whole-document settings required.
 @param work Optional parser frames, otherwise 64 local frames.
 @return A complete borrowed index or a diagnostic. A failed build may have
 modified scratch slots but exposes no partial tree.
*/
template <stable_byte_range R, detail::index_buffer I>
[[nodiscard]] result<document_view> parse_view(R&& input, I&& index,
                                               parse_options options = parse_options(),
                                               std::optional<parser_workspace> work = {}) {
    if (options.mode != framing::document || options.policy != parsing_mode::strict) {
        return fail(errc::invalid_argument, 0, stage::index);
    }
    return detail::build_index(byte_view{input}, options, std::span<index_record>{index}, nullptr,
                               work);
}

/** Indexes one full document, recording every subtree with a redundant length.

 Duplicate or decreasing keys and malformed integers remain errors.
 @tparam R Stable, contiguous range of bytes.
 @param input Immutable original source.
 @param options Logical limits. Prefix mode is rejected. Inspection is explicit.
 @param resource Resource for the index that must outlive the document.
 @param work Optional parser frames, otherwise 64 local frames.
 @return A checked index with subtree markers, or a diagnostic.
*/
template <stable_byte_range R>
[[nodiscard]] result<document_view> inspect_view(
    R&& input, parse_options options = parse_options(),
    std::pmr::memory_resource* resource = std::pmr::get_default_resource(),
    std::optional<parser_workspace> work = {}) {
    if (!resource) {
        return fail(errc::invalid_argument, 0, stage::index);
    }
    if (options.mode != framing::document) {
        return fail(errc::invalid_argument, 0, stage::index);
    }
    options.policy = parsing_mode::inspect;
    return detail::build_index(byte_view{input}, options, {}, resource, work);
}

/** Inspects a document with default limits and a borrowed PMR resource.
 @tparam R Stable, contiguous range of bytes.
 @tparam P Pointer convertible to a mutable standard memory resource or nullptr.
 @param input Original immutable bytes kept alive by the caller.
 @param resource Resource kept alive through destruction of the returned document.
 @return A checked index or a diagnostic. A null pointer yields invalid_argument.
*/
template <stable_byte_range R, detail::index_resource P>
[[nodiscard]] result<document_view> inspect_view(R&& input, P resource) {
    return inspect_view(std::forward<R>(input), parse_options(), resource);
}

/** Inspects a whole document with caller-provided index storage.

 @tparam R Stable, contiguous range of bytes.
 @tparam I Mutable, stable record range.
 @param input Immutable original source.
 @param index Exclusive storage that must outlive all handles and iterators.
 @param options Logical limits. Prefix mode is rejected. Inspection is explicit.
 @param work Optional parser frames, otherwise 64 local frames.
 @return A checked borrowed index with subtree markers, or a diagnostic.
*/
template <stable_byte_range R, detail::index_buffer I>
[[nodiscard]] result<document_view> inspect_view(R&& input, I&& index,
                                                 parse_options options = parse_options(),
                                                 std::optional<parser_workspace> work = {}) {
    if (options.mode != framing::document) {
        return fail(errc::invalid_argument, 0, stage::index);
    }
    options.policy = parsing_mode::inspect;
    return detail::build_index(byte_view{input}, options, std::span<index_record>{index}, nullptr,
                               work);
}

}  // namespace webcpp::data_formats::bencode::views

namespace webcpp::data_formats::bencode {
/** Expose the same borrowing overloads as views::parse_view. */
using views::parse_view;
}  // namespace webcpp::data_formats::bencode

#endif  // WEBCPP_DATA_FORMATS_BENCODE_VIEWS_INDEX_HPP
