// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_VIEWS_INDEX_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_VIEWS_INDEX_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/detail/machine.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>
#include <webcpp/data_formats/message_pack/views/value.hpp>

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
#include <variant>
#include <vector>

namespace webcpp::data_formats::message_pack::views {

/** A validated index over one complete document, borrowing its input.

    The document owns its records in a std::pmr vector, or binds caller
    storage. One record describes each value, map keys included. The input
    and any caller storage must outlive the document and every handle taken
    from it; moving or destroying the document invalidates its handles and
    iterators, while spans already extracted keep referring to the input.
    A temporary document cannot lend a root, and parse_view returns a
    parse_result whose arrow operator is deleted on a temporary, so neither
    `parse_view(input).value().root()` nor `parse_view(input)->root()`
    compiles: keep the result or the document in a variable first.
*/
class document_view {
    template <class>
    friend struct detail::index_builder;

    using compact_records = std::pmr::vector<detail::compact_record>;
    using wide_records = std::pmr::vector<index_record>;

    detail::table table_{};
    std::size_t used_{};
    // The records the document owns, or none when it binds caller storage. No standard container
    // exists without records: the debug MSVC STL allocates bookkeeping through a container's
    // allocator whenever one is constructed or moved, so caller storage would allocate.
    std::variant<std::monostate, compact_records, wide_records> owned_;

    document_view(byte_view input, compact_records&& records) : used_(records.size()) {
        table_.source = input;
        table_.compact = owned_.emplace<compact_records>(std::move(records)).data();
    }

    document_view(byte_view input, wide_records&& records) : used_(records.size()) {
        table_.source = input;
        table_.wide = owned_.emplace<wide_records>(std::move(records)).data();
    }

    document_view(byte_view input, index_record const* fixed, std::size_t used) : used_(used) {
        table_.source = input;
        table_.wide = fixed;
    }

public:
    /** Transfer the index without copying records or input.
        @param other Document to transfer; only the destination may be used afterwards.
    */
    document_view(document_view&& other) noexcept = default;

    /** A document is never copied implicitly. */
    document_view(document_view const&) = delete;

    /** A document is never assigned. */
    document_view& operator=(document_view const&) = delete;

    /** The root value.
        @pre This document was not moved from.
        @return A handle valid while this document, its storage and the input live.
    */
    [[nodiscard]] value_view root() const& noexcept {
        return value_view({.records = &table_, .index = 0});
    }

    /** A temporary document cannot lend a handle into its index. */
    [[nodiscard]] value_view root() const&& = delete;

    /** Records in the index.
        @return One per value, map keys included.
    */
    [[nodiscard]] std::size_t record_count() const noexcept { return used_; }

    /** The input the document describes.
        @return The borrowed bytes.
    */
    [[nodiscard]] byte_view input() const noexcept { return table_.source; }
};

/** The outcome of parse_view: a document, or a located diagnostic.

    It is a boost::system::result<document_view, diagnostic> whose arrow
    operator is deleted on a temporary. A temporary result dies at the end
    of the full expression, so `parse_view(input)->root()` would return a
    handle into a destroyed index; it does not compile, like
    `parse_view(input).value().root()`. Keep the result in a variable, or
    move the document out with value() or operator* into a variable.
*/
class parse_result : public message_pack::result<document_view> {
    // Inside the class, `result` names Boost's template with its default error type.
    using base = message_pack::result<document_view>;

public:
    /** Take the outcome of an index build.
        @param outcome A document or a diagnostic.
    */
    // Implicit on purpose: an index build returns its outcome as the parse_result kept.
    // NOLINTNEXTLINE(misc-explicit-constructor)
    parse_result(base&& outcome) : base(std::move(outcome)) {}

    // These four hide the base's arrow on purpose, to delete it on a temporary. The base's arrow
    // throws only when the precondition is broken, which noexcept turns into std::terminate.
    // NOLINTBEGIN(bugprone-derived-method-shadowing-base-method,bugprone-exception-escape)

    /** Borrow the document of a result kept in a variable.
        @pre The result holds a document.
        @return The document.
    */
    [[nodiscard]] document_view* operator->() & noexcept { return base::operator->(); }

    /** Borrow the document of a constant result kept in a variable.
        @pre The result holds a document.
        @return The document.
    */
    [[nodiscard]] document_view const* operator->() const& noexcept { return base::operator->(); }

    /** A temporary result cannot lend its document. */
    document_view const* operator->() && = delete;

    /** A temporary result cannot lend its document. */
    document_view const* operator->() const&& = delete;

    // NOLINTEND(bugprone-derived-method-shadowing-base-method,bugprone-exception-escape)
};

namespace detail {

/** Mutable caller storage with a stable lifetime. */
template <class I>
concept index_buffer =
    std::ranges::borrowed_range<I> && std::constructible_from<std::span<index_record>, I>;

/** A pointer that converts to a mutable memory resource; {} stays with the options overload. */
template <class P>
concept index_resource = (std::is_pointer_v<P> || std::is_null_pointer_v<P>) &&
                         std::convertible_to<P, std::pmr::memory_resource*>;

/** The consumer of recognizer events that writes one record per value.
    @tparam Slot Record type selected before the first byte is read.
*/
template <class Slot>
struct index_builder {
    /** Word of the record type. */
    using word = decltype(Slot::begin_);

    /** Resource of growable storage, or null for caller slots. */
    std::pmr::memory_resource* resource{};
    /** Growable storage, created with the first record: nothing is allocated before it, not even
        the bookkeeping that the debug MSVC STL allocates for each container it constructs. */
    std::optional<std::pmr::vector<Slot>> owned{};
    /** Caller slots. */
    std::span<Slot> fixed{};
    /** Records written. */
    std::size_t used{};
    /** One-based index of the innermost open container, zero at the root. */
    std::size_t top{};
    /** Upper bound of the records the document can need. */
    std::size_t max_slots{};
    /** First reservation. */
    std::size_t initial{};

    /** The record at a position.
        @param i Position below used.
        @return The record.
    */
    Slot& slot(std::size_t i) noexcept { return owned ? (*owned)[i] : fixed[i]; }

    /** Append one record, growing owned storage geometrically up to max_slots.
        @return success, workspace_exhausted or allocation_failure.
    */
    errc acquire() {
        if (resource == nullptr) {
            if (used == fixed.size()) {
                return errc::workspace_exhausted;
            }
            ++used;
            return errc::success;
        }
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        try {
#endif
            if (!owned) {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
                message_pack::detail::probe_proxy(resource);
#endif
                owned.emplace(resource);
            }
            if (used == owned->capacity()) {
                owned->reserve((used != 0u) ? used + (std::min)(used, max_slots - used) : initial);
            }
            owned->emplace_back();
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return errc::allocation_failure;
        } catch (std::length_error const&) {
            return errc::allocation_failure;
        }
#endif
        ++used;
        return errc::success;
    }

    /** Record one event: open, close or complete a value.
        @param e Event of the recognizer.
        @param end Offset of the byte after the event's token.
        @return success, or the failure of acquire().
    */
    errc consume(event const& e, std::size_t end) {
        if (e.kind == event_kind::end_array || e.kind == event_kind::end_map) {
            auto& r = slot(top - 1);
            auto const parent = static_cast<std::size_t>(r.link_);
            r.link_ = static_cast<word>(used - (top - 1));
            r.end_ = static_cast<word>(e.offset);
            top = parent;
            return errc::success;
        }
        if (auto const got = acquire(); got != errc::success) {
            return got;
        }
        auto& r = slot(used - 1);
        r.begin_ = static_cast<word>(e.offset);
        if (e.kind == event_kind::begin_array || e.kind == event_kind::begin_map) {
            r.link_ = static_cast<word>(top);
            top = used;
        } else {
            r.end_ = static_cast<word>(end);
            r.link_ = 1;
        }
        return errc::success;
    }

    /** Run the recognizer over the whole input and keep one record per value.
        @param input One complete root.
        @param options Budgets and policies.
        @param work Optional caller frames.
        @return The document, or a located diagnostic.
    */
    result<document_view> build(byte_view input, parse_options const& options,
                                std::optional<parser_workspace> work) {
        max_slots = (std::min)(input.size(), options.max_items);
        initial = (options.initial_index_capacity != 0u)
                      ? (std::min)(options.initial_index_capacity, max_slots)
                      : (std::min)(std::size_t{16}, max_slots);
        auto m = work ? message_pack::detail::machine(options, *work)
                      : message_pack::detail::machine(options);
        m.reset();
        std::size_t position = 0;
        for (;;) {
            auto const s = m.next(input.subspan(position), true);
            position += s.consumed;
            if (s.what == message_pack::detail::outcome::failed) {
                return diagnostic{.code = make_error_code(m.error()), .offset = m.error_offset()};
            }
            if (s.what != message_pack::detail::outcome::event) {
                return diagnostic{.code = make_error_code(errc::incomplete), .offset = position};
            }
            auto const& e = m.current();
            if (auto const got = consume(e, position); got != errc::success) {
                return diagnostic{make_error_code(got), e.offset};
            }
            if (s.completes_root) {
                break;
            }
        }
        if (position != input.size()) {
            return diagnostic{.code = make_error_code(errc::trailing_data), .offset = position};
        }
        if (owned) {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
            message_pack::detail::probe_proxy(resource);
            document_view document(input, std::move(*owned));
            message_pack::detail::probe_proxy(resource);
            return document;
#else
            return document_view(input, std::move(*owned));
#endif
        }
        if constexpr (std::same_as<Slot, index_record>) {
            return document_view(input, fixed.data(), used);
        } else {
            return diagnostic{.code = make_error_code(errc::invalid_state), .offset = 0};
        }
    }
};

/** Select the record width once, then index the whole input. */
inline result<document_view> build_index(byte_view input, parse_options const& options,
                                         std::span<index_record> fixed,
                                         std::pmr::memory_resource* resource,
                                         std::optional<parser_workspace> work) {
    if (resource != nullptr) {
        if (std::in_range<std::uint32_t>(input.size())) {
            index_builder<compact_record> builder;
            builder.resource = resource;
            return builder.build(input, options, work);
        }
        index_builder<index_record> builder;
        builder.resource = resource;
        return builder.build(input, options, work);
    }
    index_builder<index_record> builder;
    builder.fixed = fixed;
    return builder.build(input, options, work);
}

}  // namespace detail

/** Validate and index one complete document, borrowing its immutable bytes.

    The whole input must be exactly one root (trailing bytes are
    trailing_data). Growth of the record vector is geometric and bounded
    by the input size and the item budget; an array or map count larger
    than the remaining input fails before anything is reserved for it.
    @tparam R Contiguous, sized, borrowed range of std::byte.
    @param input Bytes kept alive and unchanged by the caller.
    @param options Budgets and policies.
    @param resource Resource of the record vector, alive until the document is destroyed.
    @param work Optional caller frames; otherwise frames grow up to the depth budget.
    @return The document, or a located diagnostic; invalid_argument for a null resource.
*/
template <stable_byte_range R>
[[nodiscard]] parse_result parse_view(
    R&& input, parse_options const& options = parse_options(),
    std::pmr::memory_resource* resource = std::pmr::get_default_resource(),
    std::optional<parser_workspace> work = {}) {
    if (!resource) {
        return result<document_view>(
            diagnostic{.code = make_error_code(errc::invalid_argument), .offset = 0});
    }
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
    byte_view const bytes(input);
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
    try {
#endif
        auto outcome = detail::build_index(bytes, options, {}, resource, work);
        if (outcome) {
            // Converting the base result to parse_result moves the document once more.
            message_pack::detail::probe_proxy(resource);
        }
        return outcome;
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
    } catch (std::bad_alloc const&) {
        return result<document_view>(diagnostic{
            .code = make_error_code(errc::allocation_failure),
            .offset = bytes.size(),
        });
    }
#endif
#else
    return detail::build_index(byte_view(input), options, {}, resource, work);
#endif
}

/** Index a document with default options and a borrowed memory resource.
    @tparam R Contiguous, sized, borrowed range of std::byte.
    @tparam P Pointer convertible to std::pmr::memory_resource*.
    @param input Bytes kept alive and unchanged by the caller.
    @param resource Resource alive until the document is destroyed; null is invalid_argument.
    @return The document, or a located diagnostic.
*/
template <stable_byte_range R, detail::index_resource P>
[[nodiscard]] parse_result parse_view(R&& input, P resource) {
    return parse_view(std::forward<R>(input), parse_options(), resource);
}

/** Index a document into caller records without allocating.

    One record per value is needed; a document with more values fails with
    workspace_exhausted. With caller frames too, the call allocates nothing.
    @tparam R Contiguous, sized, borrowed range of std::byte.
    @tparam I Mutable, borrowed range of index_record.
    @param input Bytes kept alive and unchanged by the caller.
    @param index Records, disjoint from the input, alive as long as the document.
    @param options Budgets and policies.
    @param work Optional caller frames; otherwise frames grow up to the depth budget.
    @return The document, or a located diagnostic.
*/
template <stable_byte_range R, detail::index_buffer I>
[[nodiscard]] parse_result parse_view(R&& input, I&& index,
                                      parse_options const& options = parse_options(),
                                      std::optional<parser_workspace> work = {}) {
    return detail::build_index(byte_view(input), options, std::span<index_record>(index), nullptr,
                               work);
}

}  // namespace webcpp::data_formats::message_pack::views

namespace webcpp::data_formats::message_pack {
/** The view factory, also reachable from the library namespace. */
using views::parse_view;
}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_VIEWS_INDEX_HPP
