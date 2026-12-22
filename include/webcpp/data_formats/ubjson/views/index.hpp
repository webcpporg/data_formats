// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_VIEWS_INDEX_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_VIEWS_INDEX_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/detail/machine.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>
#include <webcpp/data_formats/ubjson/views/value.hpp>
#include <webcpp/data_formats/ubjson/workspace.hpp>

#include <boost/system/result.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <memory_resource>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace webcpp::data_formats::ubjson::views {

/** A complete index of one root over borrowed input.

    The document owns a growable index allocated from a caller-selected
    memory resource, or binds caller-owned fixed storage. It is move-only;
    moving it keeps every value handle valid, because the slots do not move.
    The input bytes, the memory resource and any fixed storage must outlive
    the document and every handle taken from it.
*/
class document_view {
    friend struct detail::index_builder;

    byte_view source_;
    index_record const* records_{};
    std::size_t used_{};
    std::optional<std::pmr::vector<index_record>> owned_;

    document_view(byte_view source, index_record const* records, std::size_t used) noexcept
        : source_(source), records_(records), used_(used) {}

    document_view(byte_view source, std::pmr::vector<index_record>&& owned) noexcept
        : source_(source), used_(owned.size()), owned_(std::move(owned)) {
        records_ = owned_->data();
    }

public:
    /** Transfer the index; handles stay valid.
        @param other Document to transfer.
    */
    document_view(document_view&& other) noexcept = default;
    /** Documents are not copied implicitly. */
    document_view(document_view const&) = delete;
    /** Assignment could reallocate between resources; it is not provided. */
    document_view& operator=(document_view&&) = delete;
    /** Documents are not copied implicitly. */
    document_view& operator=(document_view const&) = delete;

    /** Borrow the root value.
        @return A handle valid while the input and the index storage live.
    */
    [[nodiscard]] value_view root() const& noexcept {
        return value_view{detail::node{
            .source = source_,
            .records = records_,
            .index = 0,
            .element = detail::no_element,
        }};
    }

    /** A temporary document cannot lend its index. */
    [[nodiscard]] value_view root() const&& = delete;

    /** Number of index slots in use.
        @return One per value and key, except the elements of optimized
        fixed-size arrays.
    */
    [[nodiscard]] std::size_t record_count() const noexcept { return used_; }

    /** The indexed input.
        @return The bytes given to parse_view.
    */
    [[nodiscard]] byte_view source() const noexcept { return source_; }
};

namespace detail {

/** Mutable caller storage for index slots. */
template <class I>
concept index_buffer =
    std::constructible_from<std::span<index_record>, I> && std::ranges::borrowed_range<I>;

/** A pointer convertible to a mutable memory resource; an untyped {} is not one. */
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

/** The event consumer that writes one slot per indexed value and key. */
struct index_builder {
    /** Growable slots from a memory resource, when used. */
    std::optional<std::pmr::vector<index_record>> owned;
    /** Caller slots, when no resource is used. */
    std::span<index_record> fixed;
    /** Slots written so far. */
    std::size_t used{};
    /** One-based slot of the innermost open container; zero at the root. */
    std::size_t open{};
    /** First capacity of growable slots. */
    std::size_t initial{};
    /** Most growable slots: one per input byte. */
    std::size_t max_slots{};

    /** The slot at a position. */
    index_record& slot(std::size_t i) noexcept { return owned ? (*owned)[i] : fixed[i]; }

    /** Acquire the next slot, or report why not. */
    errc acquire() {
        if (!owned) {
            if (used == fixed.size()) {
                return errc::workspace_exhausted;
            }
            fixed[used++] = {};
            return errc::success;
        }
        if (used == max_slots) {
            return errc::size_limit_exceeded;
        }
        if (used == owned->capacity()) {
            auto const grown = (used != 0u) ? used + (std::min)(used, max_slots - used) : initial;
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
            try {
#endif
                owned->reserve(grown);
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
            } catch (std::bad_alloc const&) {
                return errc::allocation_failure;
            } catch (std::length_error const&) {
                return errc::allocation_failure;
            }
#endif
        }
        owned->emplace_back();
        ++used;
        return errc::success;
    }

    /** Record one event of the machine. */
    errc on(event const& e) {
        switch (e.kind) {
            case event_kind::noop: return errc::success;
            case event_kind::array_end:
            case event_kind::object_end: {
                auto& r = slot(open - 1);
                auto const parent = r.next_;
                r.end_ = e.end;
                r.count_ = e.length;
                r.next_ = used - (open - 1);
                open = parent;
                return errc::success;
            }
            default: break;
        }
        if (auto const why = acquire(); why != errc::success) {
            return why;
        }
        auto& r = slot(used - 1);
        r.begin_ = e.begin;
        r.payload_ = e.payload;
        r.end_ = e.end;
        r.type_ = e.type;
        r.element_type_ = e.element_type;
        r.flags_ = static_cast<std::uint8_t>(
            (e.kind == event_kind::key ? key_flag : 0U) | (e.typed ? typed_flag : 0U) |
            (e.counted ? counted_flag : 0U) | (e.integral ? integral_flag : 0U));
        if (e.kind == event_kind::array_begin || e.kind == event_kind::object_begin) {
            r.next_ = open;
            open = used;
        } else {
            r.next_ = 1;
            r.count_ = e.length;
        }
        return errc::success;
    }

    /** Index one complete root and publish it only when the whole input is valid. */
    boost::system::result<document_view, diagnostic> build(byte_view input,
                                                           parse_options const& options,
                                                           std::optional<parser_workspace> work) {
        if (owned) {
            // Every slot covers at least one input byte.
            max_slots = (std::max<std::size_t>)(1, input.size());
            max_slots = (std::min)(max_slots, owned->max_size());
            auto const hint = options.initial_index_capacity;
            initial = (std::min)((hint != 0u) ? hint : std::size_t{16}, max_slots);
        }
        ubjson::detail::machine m(options.limits, work);
        m.collapse(true);
        std::size_t pos = 0;
        for (;;) {
            auto const s = m.next(input.subspan(pos), true);
            pos += s.consumed;
            using status = ubjson::detail::machine::status;
            if (s.result == status::failed) {
                return diagnostic{.code = m.error(), .offset = m.error_offset()};
            }
            if (s.result == status::need_input) {
                return diagnostic{.code = make_error_code(errc::incomplete), .offset = pos};
            }
            if (s.result == status::event) {
                if (auto const why = on(m.current()); why != errc::success) {
                    return diagnostic{.code = make_error_code(why), .offset = m.current().begin};
                }
            }
            if (m.done()) {
                break;
            }
        }
        pos += ubjson::detail::leading_noops(input.subspan(pos));
        if (pos != input.size()) {
            return diagnostic{.code = make_error_code(errc::trailing_data), .offset = pos};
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

// readability-trailing-comma takes the comma after an empty {} argument for a
// trailing comma of that list.
// NOLINTBEGIN(readability-trailing-comma)
/** Index one complete root over stable input, allocating slots from a resource.

    The whole input must be one root, optionally surrounded by no-op bytes.
    Nothing is published unless the entire input is valid. Slot growth is
    geometric and bounded by the input size.
    @tparam R Contiguous, sized, borrowed range of std::byte.
    @param input Bytes kept alive and unchanged while the document is used.
    @param options Budgets and an initial slot estimate.
    @param resource Resource that outlives the document; null is invalid_argument.
    @param work Optional caller frames for nesting.
    @return The document, or the first failure with its absolute offset.
*/
template <stable_byte_range R>
[[nodiscard]] boost::system::result<document_view, diagnostic> parse_view(
    R&& input, parse_options const& options = {},
    std::pmr::memory_resource* resource = std::pmr::get_default_resource(),
    std::optional<parser_workspace> work = {}) {
    if (!resource) {
        return diagnostic{.code = make_error_code(errc::invalid_argument), .offset = 0};
    }
    byte_view const bytes(input);
    detail::index_builder builder;
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    try {
#endif
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
        detail::probe_proxy(resource);
#endif
        builder.owned.emplace(resource);
        return builder.build(bytes, options, work);
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    } catch (std::bad_alloc const&) {
        // Slot growth has its own diagnostic at the token that exhausted the resource.
        return diagnostic{.code = make_error_code(errc::allocation_failure),
                          .offset = builder.owned ? bytes.size() : 0};
    }
#endif
}

/** Index one root with default options and a caller-selected resource.
    @tparam R Contiguous, sized, borrowed range of std::byte.
    @tparam P Pointer convertible to std::pmr::memory_resource*, or nullptr.
    @param input Bytes kept alive and unchanged while the document is used.
    @param resource Resource that outlives the document; null is invalid_argument.
    @return The document or a diagnostic.
*/
template <stable_byte_range R, detail::index_resource P>
[[nodiscard]] boost::system::result<document_view, diagnostic> parse_view(R&& input, P resource) {
    return parse_view(std::forward<R>(input), parse_options{}, resource);
}

/** Index one root without allocating index records.

    The index uses only the given slots and, unless a workspace is given,
    nesting frames that grow on demand.
    @tparam R Contiguous, sized, borrowed range of std::byte.
    @tparam I Mutable, borrowed range of index_record.
    @param input Bytes kept alive and unchanged while the document is used.
    @param index Exclusive slots that outlive the document; workspace_exhausted when too few.
    @param options Budgets of the root.
    @param work Optional caller frames for nesting.
    @return The document or a diagnostic.
*/
template <stable_byte_range R, detail::index_buffer I>
[[nodiscard]] boost::system::result<document_view, diagnostic> parse_view(
    R&& input, I&& index, parse_options const& options = {},
    std::optional<parser_workspace> work = {}) {
    detail::index_builder builder;
    builder.fixed = std::span<index_record>(index);
    return builder.build(byte_view(input), options, work);
}

// NOLINTEND(readability-trailing-comma)

}  // namespace webcpp::data_formats::ubjson::views

namespace webcpp::data_formats::ubjson {
/** The index factory, also available as views::parse_view. */
using views::parse_view;
}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_VIEWS_INDEX_HPP
