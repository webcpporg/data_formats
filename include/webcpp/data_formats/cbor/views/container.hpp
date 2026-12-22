// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VIEWS_CONTAINER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VIEWS_CONTAINER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <cassert>
#include <webcpp/data_formats/cbor/views/item.hpp>

namespace webcpp::data_formats::cbor::detail {
/** Access bridge for checked index records and parent descriptors. */
struct index_access;
}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor::views {

/** Caller-owned index storage. */
class index_workspace;
/** A checked forward range backed by caller-owned records.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Map Whether records describe map entries.
*/
template <class Traits, bool Map>
class basic_indexed_view;
/** A checked array range preserving the selected traits.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
using basic_indexed_array_view = basic_indexed_view<Traits, false>;
/** A checked map range preserving the selected traits.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
using basic_indexed_map_view = basic_indexed_view<Traits, true>;

/** End marker for lazy error-aware traversal. */
struct item_sentinel {};

/** End marker for map-entry traversal. */
using entry_sentinel = item_sentinel;

/** One ordered map entry preserving arbitrary key kinds and duplicate entries.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
struct basic_entry_view {
    /** The independently borrowed key descriptor. */
    basic_item_view<Traits> key;
    /** The independently borrowed value descriptor. */
    basic_item_view<Traits> value;

    /** Constructs an entry only after both headers were recognized.
     @param entry_key Recognized key.
     @param entry_value Recognized value.
    */
    basic_entry_view(basic_item_view<Traits> entry_key, basic_item_view<Traits> entry_value)
        : key(entry_key), value(entry_value) {}
};

/** Independent error-aware traversal without standard iterator complexity
 claims.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Map Whether traversal yields complete map entries.
 @tparam Sequence Whether traversal walks consecutive top-level roots.
*/
template <class Traits, bool Map, bool Sequence = false>
class basic_traversal_iterator {
    static_assert(!Map || !Sequence);

public:
    /** The success element, distinct from the fallible dereference result. */
    using element_type = std::conditional_t<Map, basic_entry_view<Traits>, basic_item_view<Traits>>;
    /** The cached value-or-diagnostic step type. */
    using result_type = basic_result<element_type, Traits>;

private:
    /** Owned parent descriptor, never a pointer into a temporary range. */
    detail::view_descriptor<Traits> parent_{};
    /** Traversal-local header work count. */
    detail::traversal_state work_{};
    /** Next physical child position. */
    std::size_t position_{};
    /** Current element or pair index. */
    std::uint64_t index_{};
    /** Empty means normal end; an error remains observable until increment. */
    std::optional<result_type> cached_{};

    /** Builds one child's owned ancestor prefix. */
    [[nodiscard]] basic_diagnostic<Traits> ancestry(path_kind relation) const {
        auto prefix = parent_.ancestry;
        if constexpr (!Sequence) {
            prefix.append({relation, index_});
        }
        return prefix;
    }

    /** Recognizes a child header with inherited depth and location metadata. */
    basic_result<basic_item_view<Traits>, Traits> recognize(std::size_t position,
                                                            path_kind relation) {
        const auto prefix = ancestry(relation);
        const auto value =
            detail::read_header<Traits>(parent_.input, position, parent_.options, work_);
        if (!value) {
            return detail::prefix_path(value.error(), prefix);
        }
        const auto depth = Sequence ? 0 : parent_.depth + 1;
        const auto allowed = detail::check_depth<Traits>(*value, depth, parent_.options);
        if (!allowed) {
            return detail::prefix_path(allowed.error(), prefix);
        }
        return detail::view_access::item(
            detail::view_descriptor<Traits>{parent_.input, *value, parent_.options, depth, prefix});
    }

    /** Finds one already charged child's end without requiring text validity. */
    basic_result<std::size_t, Traits> skip(basic_item_view<Traits> const& item) {
        const auto& state = detail::view_access::get(item);
        detail::structural_scanner<Traits> scanner(state.input, state.options, {.utf8 = false},
                                                   work_, state.depth);
        const auto end = scanner.run(state.value);
        if (!end) {
            return detail::prefix_path(end.error(), state.ancestry);
        }
        return *end;
    }

    /** Checks only the boundary at which a complete element or pair may end. */
    [[nodiscard]] bool at_end() const noexcept {
        if constexpr (Sequence) {
            return position_ == parent_.input.size();
        } else {
            if (!parent_.value.indefinite) {
                return index_ == parent_.value.argument;
            }
            return position_ < parent_.input.size() && parent_.input[position_] == 0xff;
        }
    }

    /** Prepares a stable cached result or normal end. */
    void prepare() {
        cached_.reset();
        if (at_end()) {
            return;
        }
        const auto first =
            recognize(position_, Map ? path_kind::map_key : path_kind::array_element);
        if (!first) {
            cached_.emplace(first.error());
            return;
        }
        if constexpr (Map) {
            const auto end = skip(*first);
            if (!end) {
                cached_.emplace(end.error());
                return;
            }
            const auto second = recognize(*end, path_kind::map_value);
            if (!second) {
                cached_.emplace(second.error());
                return;
            }
            cached_.emplace(basic_entry_view<Traits>(*first, *second));
        } else {
            cached_.emplace(*first);
        }
    }

public:
    /** Constructs an end/singular descriptor. */
    basic_traversal_iterator() = default;

    /** Begins one independent traversal from a recognized parent or sequence
     descriptor.
     @param parent Immutable descriptor owned by this iterator.
    */
    explicit basic_traversal_iterator(detail::view_descriptor<Traits> parent)
        : parent_(parent), position_(Sequence ? 0 : parent.value.payload) {
        const auto configuration =
            detail::check_read_options<Traits>(parent.options, parent.input.size());
        if (!configuration) {
            cached_.emplace(configuration.error());
            return;
        }
        if constexpr (!Sequence) {
            work_.examined = parent.value.tag_count + 1;
        }
        prepare();
    }

    /** Returns the prepared result without rescanning or advancing.
     @pre This iterator is not at end.
     @return An independent value or owned diagnostic.
    */
    [[nodiscard]] result_type operator*() const {
        assert(cached_.has_value());
        // End is exactly the disengaged cache. The iterator precondition
        // above is checked by the assertion unless NDEBUG is defined.
        return *cached_;  // NOLINT(bugprone-unchecked-optional-access)
    }

    /** Skips the current subtree or consumes the current error element.
     @pre This iterator is not at end.
     @return This independent iterator after advancing.
    */
    basic_traversal_iterator& operator++() {
        if (!cached_) {
            return *this;
        }
        if (!*cached_) {
            cached_.reset();
            return *this;
        }
        const auto item = [&] {
            if constexpr (Map) {
                return (*cached_)->value;
            } else {
                return **cached_;
            }
        }();
        const auto end = skip(item);
        if (!end) {
            cached_.emplace(end.error());
            return *this;
        }
        position_ = *end;
        ++index_;
        prepare();
        return *this;
    }

    /** Advances while preserving the prior cached result and position.
     @return An independent copy before advancement.
    */
    basic_traversal_iterator operator++(int) {
        auto old = *this;
        ++*this;
        return old;
    }

    /** Compares an iterator with the nonparsing end marker.
     @param iterator The traversal position.
     @param sentinel The end marker.
     @return Whether normal end has been reached.
    */
    friend bool operator==(basic_traversal_iterator const& iterator,
                           item_sentinel sentinel) noexcept {
        static_cast<void>(sentinel);
        return !iterator.cached_;
    }
};

/** Lazy array-item iterator preserving the selected traits.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
using basic_item_iterator = basic_traversal_iterator<Traits, false>;
/** Lazy map-entry iterator preserving the selected traits.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
using basic_entry_iterator = basic_traversal_iterator<Traits, true>;

/** A borrowed ordered array whose children are recognized lazily.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_array_view {
    /** Independent recognized parent state. */
    detail::view_descriptor<Traits> state_;
    /** Typed item access establishes the array kind. */
    friend class basic_item_view<Traits>;
    /** Checked index construction can borrow this immutable descriptor. */
    friend struct detail::index_access;

    /** Binds an already recognized array. */
    explicit basic_array_view(detail::view_descriptor<Traits> state) : state_(state) {}

public:
    /** Returns an independent range descriptor.
     @return A lazy range of result-bearing items.
    */
    [[nodiscard]] basic_array_view items() const { return basic_array_view(state_); }

    /** Prepares the first child or its diagnostic.
     @return An independent lazy iterator.
    */
    [[nodiscard]] basic_item_iterator<Traits> begin() const {
        return basic_item_iterator<Traits>(state_);
    }

    /** Constructs a sentinel without reading input.
     @return The end marker.
    */
    [[nodiscard]] item_sentinel end() const noexcept { return {}; }

    /** Returns the untrusted declared count without scanning.
     @return The header count, or nullopt for indefinite form.
    */
    [[nodiscard]] std::optional<std::uint64_t> declared_size() const noexcept {
        return state_.value.declared_size();
    }

    /** Traverses to a positional child without inspecting later siblings.
     @param index Zero-based requested position.
     @return The recognized child or an encountered structural/range error.
    */
    [[nodiscard]] basic_result<basic_item_view<Traits>, Traits> at(std::size_t index) const {
        std::size_t position = 0;
        for (auto item : items()) {
            if (!item) {
                return item.error();
            }
            if (position == index) {
                return *item;
            }
            ++position;
        }
        auto error = detail::prefix_path(
            detail::failure<Traits>(errc::number_out_of_range, error_stage::conversion,
                                    state_.value.start, state_.value.start),
            state_.ancestry);
        error.append({path_kind::array_element, index});
        return error;
    }

    /** Builds a checked forward range over caller-owned records.
     @param workspace Exclusive storage borrowed by the returned view.
     @return A checked array or a validation/storage diagnostic.
    */
    [[nodiscard]] basic_result<basic_indexed_array_view<Traits>, Traits> indexed(
        index_workspace& workspace) const;

    /** Scans every child and reports structural failures.
     @return The actual count without claiming constant-time sizing.
    */
    [[nodiscard]] basic_result<std::size_t, Traits> count() const {
        std::size_t count = 0;
        for (auto item : items()) {
            if (!item) {
                return item.error();
            }
            ++count;
        }
        return count;
    }
};

/** A borrowed ordered map retaining arbitrary keys and duplicates.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_map_view {
    /** Independent recognized parent state. */
    detail::view_descriptor<Traits> state_;
    /** Typed item access establishes the map kind. */
    friend class basic_item_view<Traits>;
    /** Checked index construction can borrow this immutable descriptor. */
    friend struct detail::index_access;

    /** Binds an already recognized map. */
    explicit basic_map_view(detail::view_descriptor<Traits> state) : state_(state) {}

public:
    /** Returns an independent map-entry range.
     @return A range of result-bearing complete entries.
    */
    [[nodiscard]] basic_map_view entries() const { return basic_map_view(state_); }

    /** Prepares both headers of the first entry or a diagnostic.
     @return An independent lazy iterator.
    */
    [[nodiscard]] basic_entry_iterator<Traits> begin() const {
        return basic_entry_iterator<Traits>(state_);
    }

    /** Constructs a sentinel without reading input.
     @return The end marker.
    */
    [[nodiscard]] entry_sentinel end() const noexcept { return {}; }

    /** Returns the untrusted pair count without scanning.
     @return The declared pair count, or nullopt for indefinite form.
    */
    [[nodiscard]] std::optional<std::uint64_t> declared_size() const noexcept {
        return state_.value.declared_size();
    }

    /** Builds a checked forward range over caller-owned records.
     @param workspace Exclusive storage borrowed by the returned view.
     @return A checked map or a validation/storage diagnostic.
    */
    [[nodiscard]] basic_result<basic_indexed_map_view<Traits>, Traits> indexed(
        index_workspace& workspace) const;

    /** Scans every key and value and reports structural failures.
     @return The actual pair count without constant-time sizing claims.
    */
    [[nodiscard]] basic_result<std::size_t, Traits> count() const {
        std::size_t count = 0;
        for (auto entry : entries()) {
            if (!entry) {
                return entry.error();
            }
            ++count;
        }
        return count;
    }
};

/** Default-capacity array view. */
using array_view = basic_array_view<default_traits>;
/** Default-capacity map view. */
using map_view = basic_map_view<default_traits>;
/** Default-capacity map entry. */
using entry_view = basic_entry_view<default_traits>;
/** Default-capacity array iterator. */
using item_iterator = basic_item_iterator<default_traits>;
/** Default-capacity map iterator. */
using entry_iterator = basic_entry_iterator<default_traits>;

/** Opens a recognized array without scanning descendants.
 @tparam Traits Fixed storage and diagnostic capacities.
 @return The borrowed array or type_mismatch.
*/
template <class Traits>
inline basic_result<basic_array_view<Traits>, Traits> basic_item_view<Traits>::as_array() const {
    if (type() != kind::array) {
        return conversion_error(errc::type_mismatch);
    }
    return basic_array_view<Traits>(state_);
}

/** Opens a recognized map without scanning descendants.
 @tparam Traits Fixed storage and diagnostic capacities.
 @return The borrowed map or type_mismatch.
*/
template <class Traits>
inline basic_result<basic_map_view<Traits>, Traits> basic_item_view<Traits>::as_map() const {
    if (type() != kind::map) {
        return conversion_error(errc::type_mismatch);
    }
    return basic_map_view<Traits>(state_);
}

}  // namespace webcpp::data_formats::cbor::views

#endif  // WEBCPP_DATA_FORMATS_CBOR_VIEWS_CONTAINER_HPP
