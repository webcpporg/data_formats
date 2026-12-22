// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_VIEWS_INDEX_HPP
#define WEBCPP_DATA_FORMATS_BSON_VIEWS_INDEX_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/detail/machine.hpp>
#include <webcpp/data_formats/bson/detail/stack.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/events.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>
#include <webcpp/data_formats/bson/views/value.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace webcpp::data_formats::bson::views {

namespace detail {
struct index_builder;
}  // namespace detail

/** A move-only owner of a complete index over one borrowed document.

    The input bytes, and any caller-provided record storage, must outlive the
    document and every handle taken from it. Moving the document keeps
    handles valid (the records do not move); destroying it invalidates them.
    Spans extracted from handles refer to the input only.
*/
class document_view {
    friend struct detail::index_builder;

    byte_view source_;
    // The records the index owns; none over caller storage, where no container
    // is constructed at all: a debug MSVC container allocates a block through
    // its allocator whenever it is constructed or moved, even when empty.
    std::optional<std::pmr::vector<index_record>> owned_;
    index_record const* records_{};
    std::size_t used_{};

    document_view(byte_view source, std::pmr::vector<index_record>&& owned) noexcept
        : source_(source),
          owned_(std::move(owned)),
          records_(owned_->data()),
          used_(owned_->size()) {}

    document_view(byte_view source, index_record const* fixed, std::size_t used) noexcept
        : source_(source), records_(fixed), used_(used) {}

public:
    /** Take the index without copying it.
        @param other Document left without an index.
    */
    document_view(document_view&& other) noexcept = default;

    /** A document owns its index and is not copyable. */
    document_view(document_view const&) = delete;
    /** A document owns its index and is not assignable. */
    document_view& operator=(document_view const&) = delete;
    /** A document owns its index and is not assignable. */
    document_view& operator=(document_view&&) = delete;

    /** Borrow the root document.
        @return A handle valid while this document and the input live.
    */
    [[nodiscard]] value_view root() const& noexcept {
        return value_view{detail::node{.source = source_.data(), .records = records_, .at = 0}};
    }

    /** A temporary document cannot lend its index. */
    [[nodiscard]] value_view root() const&& = delete;

    /** The number of index records: the root and one per element.
        @return Records in use.
    */
    [[nodiscard]] std::size_t record_count() const noexcept { return used_; }

    /** The indexed input.
        @return The bytes given to parse_view.
    */
    [[nodiscard]] byte_view source() const noexcept { return source_; }
};

namespace detail {

/** Caller storage for records: a mutable contiguous range that outlives the call. */
template <class I>
concept index_buffer =
    std::constructible_from<std::span<index_record>, I> && std::ranges::borrowed_range<I>;

/** A pointer argument that selects a memory resource, so `{}` keeps parse_options. */
template <class P>
concept index_resource = (std::is_pointer_v<P> || std::is_null_pointer_v<P>) &&
                         std::convertible_to<P, std::pmr::memory_resource*>;

#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
/** Detect a refusing resource before a checked iterator proxy is needed. */
inline void probe_proxy(std::pmr::memory_resource* resource) {
    // MSVC allocates this block inside noexcept vector constructors and moves.
    // A refusal here still reaches the operation's allocation error handler.
    using proxy = std::_Container_proxy;
    auto* const block = resource->allocate(sizeof(proxy), alignof(proxy));
    resource->deallocate(block, sizeof(proxy), alignof(proxy));
}
#endif

/** Builds the record table from the recognizer's events. */
struct index_builder {
    /** Growable records, when the index owns them. */
    std::optional<std::pmr::vector<index_record>> owned;
    /** Caller records, when the index does not own them. */
    std::span<index_record> fixed;
    /** Records in use. */
    std::size_t used{};

    /** Append a record, or return null when caller storage is full. */
    index_record* add(index_record const& r) {
        if (owned) {
            owned->push_back(r);
            ++used;
            return &owned->back();
        }
        if (used == fixed.size()) {
            return nullptr;
        }
        fixed[used] = r;
        return &fixed[used++];
    }

    /** The record at a position. */
    index_record& at(std::uint32_t i) noexcept { return owned ? (*owned)[i] : fixed[i]; }

    /** Check and index one document. */
    result<document_view> build(byte_view input, parse_options const& options,
                                std::pmr::memory_resource* frames,
                                std::pmr::memory_resource* records = nullptr) {
        if (frames == nullptr) {
            return diagnostic{.code = make_error_code(errc::invalid_argument), .offset = 0};
        }
        std::size_t consumed = 0;
#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
        try {
#endif
            if (records != nullptr) {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
                probe_proxy(records);
#endif
                owned.emplace(records);
            }
            return read(input, options, frames, consumed);
#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return diagnostic{
                .code = make_error_code(errc::allocation_failure),
                .offset = consumed,
            };
        }
#endif
    }

    /** Track the last completed step so a failed allocation has a byte offset. */
    result<document_view> read(byte_view input, parse_options const& options,
                               std::pmr::memory_resource* frames, std::size_t& consumed) {
        if (input.size() > format_max_size) {
            return diagnostic{.code = make_error_code(errc::document_too_large), .offset = 0};
        }
        if (owned) {
            // Every element needs at least two bytes, the root five.
            auto const most = (input.size() / 2) + 1;
            auto const hint = options.initial_index_capacity;
            owned->reserve((hint != 0u) ? (std::min)(hint, most)
                                        : (std::min)(most, std::size_t{16}));
        }
        bson::detail::machine m(options, frames);
        bson::detail::small_stack<std::uint32_t, 16> open(frames);
        for (;;) {
            event e;
            auto const r = m.step(input.subspan(consumed), true, e);
            consumed += r.consumed;
            if (r.status == bson::detail::step_status::failed) {
                return diagnostic{.code = make_error_code(m.error()), .offset = m.error_offset()};
            }
            if (r.status != bson::detail::step_status::event) {
                break;
            }
            auto const index = static_cast<std::uint32_t>(used);
            auto const end_here = static_cast<std::uint32_t>(m.position());
            index_record rec{
                .element = static_cast<std::uint32_t>(e.element),
                .value = static_cast<std::uint32_t>(e.offset),
                .end = end_here,
                .next = index + 1,
                .count = 0,
                .type = e.type,
            };
            bool opened = false;
            switch (e.kind) {
                case event_kind::document_begin:
                case event_kind::array_begin:
                case event_kind::code_with_scope_begin:
                    rec.end = static_cast<std::uint32_t>(e.offset + e.length);
                    if (e.kind == event_kind::document_begin) {
                        rec.type = element_type::document;
                    }
                    opened = true;
                    break;
                case event_kind::document_end:
                case event_kind::array_end:
                case event_kind::code_with_scope_end: at(open.pop()).next = index; continue;
                case event_kind::scalar:
                case event_kind::binary:
                case event_kind::regex_options:
                case event_kind::db_pointer_id: break;
                case event_kind::text:
                    if (e.type == element_type::javascript_with_scope) {
                        continue;
                    }
                    break;
                default: continue;
            }
            if (!open.empty()) {
                ++at(open.top()).count;
            }
            if (add(rec) == nullptr) {
                return diagnostic{
                    .code = make_error_code(errc::workspace_exhausted),
                    .offset = e.offset,
                };
            }
            if (opened) {
                open.push(index, options.limits.max_depth + 1);
            }
        }
        if (consumed != input.size()) {
            return diagnostic{.code = make_error_code(errc::trailing_data), .offset = consumed};
        }
        if (owned) {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
            auto* const resource = owned->get_allocator().resource();
            probe_proxy(resource);
            document_view document{input, std::move(*owned)};
            probe_proxy(resource);
            return document;
#else
            return document_view{input, std::move(*owned)};
#endif
        }
        return document_view{input, fixed.data(), used};
    }
};

}  // namespace detail

/** Check one complete document and index it, borrowing its bytes.

    The input must be exactly one document (trailing bytes are trailing_data).
    Records grow geometrically from the resource; one record per element.
    @tparam R Stable contiguous byte range.
    @param input Bytes kept alive and unchanged by the caller.
    @param options Limits and policies.
    @param resource Non-null resource for records and for nesting beyond 16
    levels, outliving the document.
    @return The document, or a located diagnostic.
*/
template <stable_byte_range R>
[[nodiscard]] result<document_view> parse_view(
    R&& input, parse_options const& options = parse_options(),
    std::pmr::memory_resource* resource = std::pmr::get_default_resource()) {
    if (!resource) {
        return diagnostic{.code = make_error_code(errc::invalid_argument), .offset = 0};
    }
    detail::index_builder b;
    return b.build(borrow(input), options, resource, resource);
}

/** Index with default options and a resource.
    @tparam R Stable contiguous byte range.
    @tparam P Pointer convertible to std::pmr::memory_resource*.
    @param input Bytes kept alive and unchanged by the caller.
    @param resource Resource outliving the document; null is invalid_argument.
    @return The document, or a located diagnostic.
*/
template <stable_byte_range R, detail::index_resource P>
[[nodiscard]] result<document_view> parse_view(R&& input, P resource) {
    return parse_view(std::forward<R>(input), parse_options(), resource);
}

/** Index into caller storage without allocating records.

    A document nested 16 levels deep or less allocates nothing at all, from
    any resource; deeper nesting takes frames from `frames`. Pass
    std::pmr::null_memory_resource() with a max_depth of 16 or less to
    forbid every allocation.
    @tparam R Stable contiguous byte range.
    @tparam I Mutable contiguous range of index_record that outlives the document.
    @param input Bytes kept alive and unchanged by the caller.
    @param index Record storage; too few records is workspace_exhausted.
    @param options Limits and policies.
    @param frames Resource for deep nesting.
    @return The document, or a located diagnostic. A failed build may have
    written records but exposes none.
*/
template <stable_byte_range R, detail::index_buffer I>
[[nodiscard]] result<document_view> parse_view(
    R&& input, I&& index, parse_options const& options = parse_options(),
    std::pmr::memory_resource* frames = std::pmr::get_default_resource()) {
    detail::index_builder b;
    b.fixed = std::span<index_record>(index);
    return b.build(borrow(input), options, frames);
}

}  // namespace webcpp::data_formats::bson::views

namespace webcpp::data_formats::bson {
/** The view factories, also reachable from the library namespace. */
using views::parse_view;
}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_VIEWS_INDEX_HPP
