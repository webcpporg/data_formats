// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VIEWS_INDEX_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VIEWS_INDEX_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/view.hpp>

namespace webcpp::data_formats::cbor::views {

/** Caller-stored relative locations and recognized metadata for one indexed
 * element or pair. */
class index_record {
    /** First item metadata, using offsets relative to the original input. */
    detail::header first_{};
    /** First complete encoded extent length. */
    std::size_t first_length_{};
    /** Second item metadata for a map pair. */
    detail::header second_{};
    /** Second complete encoded extent length. */
    std::size_t second_length_{};
    /** Index construction is the sole writer. */
    friend struct detail::index_access;
    /** Indexed readers can expose the already checked metadata.
     @tparam Traits Fixed storage and diagnostic capacities.
     @tparam Map Whether this is a map index.
    */
    template <class Traits, bool Map>
    friend class basic_indexed_view;

public:
    /** Constructs unused record storage. */
    index_record() = default;
};

/** Typed caller-owned storage for building a checked index. */
class index_workspace {
    /** Mutable records available to one index build. */
    std::span<index_record> records_;
    /** The builder is the sole mutation bridge. */
    friend struct detail::index_access;

public:
    /** Binds typed storage without allocating.
     @param records Caller-owned records that outlive the resulting view and
     iterators.
     @note Reusing this storage invalidates previously built indexed views.
    */
    explicit index_workspace(std::span<index_record> records) : records_(records) {}

    /** Reports available records.
     @return The constant-time storage capacity.
    */
    [[nodiscard]] std::size_t capacity() const noexcept { return records_.size(); }
};

/** An indexed map entry whose key and value extents were structurally and text
 validated.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
struct basic_checked_entry_view {
    /** Checked key with a known encoded extent. */
    basic_validated_item_view<Traits> key;
    /** Checked value with a known encoded extent. */
    basic_validated_item_view<Traits> value;

    /** Binds both checked item descriptors.
     @param entry_key Checked key.
     @param entry_value Checked value.
    */
    basic_checked_entry_view(basic_validated_item_view<Traits> entry_key,
                             basic_validated_item_view<Traits> entry_value)
        : key(entry_key), value(entry_value) {}
};

/** A caller-indexed borrowed forward range with constant-time position
 operations.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Map Whether elements are checked map pairs.
*/
template <class Traits, bool Map>
class basic_indexed_view : public std::ranges::view_interface<basic_indexed_view<Traits, Map>> {
    /** Immutable parent input and ancestry. */
    detail::view_descriptor<Traits> parent_{};
    /** Checked caller-owned records. */
    std::span<index_record const> records_{};
    /** Only successful builders publish a checked index. */
    friend struct detail::index_access;

    /** Binds a successfully completed index. */
    basic_indexed_view(detail::view_descriptor<Traits> parent,
                       std::span<index_record const> records)
        : parent_(parent), records_(records) {}

    /** Constructs a checked child using only recorded offsets and fixed-size
     * metadata. */
    static basic_validated_item_view<Traits> child(detail::view_descriptor<Traits> const& parent,
                                                   detail::header const& header, std::size_t length,
                                                   path_kind relation, std::size_t position) {
        auto prefix = parent.ancestry;
        prefix.append({relation, position});
        const auto item = detail::view_access::item(detail::view_descriptor<Traits>{
            parent.input,
            header,
            parent.options,
            parent.depth + 1,
            prefix,
        });
        return detail::view_access::checked(item, parent.input.subspan(header.start, length), {});
    }

public:
    /** The nonfallible iteration value with already validated structural extents.
     */
    using element_type = std::conditional_t<Map, basic_checked_entry_view<Traits>,
                                            basic_validated_item_view<Traits>>;

    /** An independent standard forward iterator with no subtree scans. */
    class iterator {
        /** Owned input/ancestry descriptor independent of the range object's
         * lifetime. */
        detail::view_descriptor<Traits> parent_{};
        /** Caller-owned index records. */
        std::span<index_record const> records_{};
        /** Current record or end position. */
        std::size_t position_{};

    public:
        /** The standard iterator category. */
        using iterator_category = std::forward_iterator_tag;
        /** The standard iterator concept. */
        using iterator_concept = std::forward_iterator_tag;
        /** Checked element value. */
        using value_type = element_type;
        /** Signed representable difference between positions. */
        using difference_type = std::ptrdiff_t;
        /** Checked elements are lightweight by-value descriptors. */
        using reference = value_type;

        /** Constructs a singular/default iterator. */
        iterator() = default;

        /** Binds a position in a successfully built index.
         @param parent Owned immutable input and ancestry descriptor.
         @param records Checked caller-owned records.
         @param position Current position, including the end position.
        */
        iterator(detail::view_descriptor<Traits> parent, std::span<index_record const> records,
                 std::size_t position)
            : parent_(parent), records_(records), position_(position) {}

        /** Returns the checked record without reading encoded headers or
         descendants.
         @pre This iterator is dereferenceable.
         @return An independent checked item or pair.
        */
        value_type operator*() const {
            auto const& record = records_[position_];
            auto const first = basic_indexed_view::child(
                parent_, record.first_, record.first_length_,
                Map ? path_kind::map_key : path_kind::array_element, position_);
            if constexpr (Map) {
                auto const second =
                    basic_indexed_view::child(parent_, record.second_, record.second_length_,
                                              path_kind::map_value, position_);
                return value_type(first, second);
            } else {
                return first;
            }
        }

        /** Advances one record in constant time.
         @pre This iterator is not at end.
         @return This iterator after advancing.
        */
        iterator& operator++() noexcept {
            ++position_;
            return *this;
        }

        /** Advances while preserving the prior position.
         @return An independent old iterator value.
        */
        iterator operator++(int) noexcept {
            auto old = *this;
            ++*this;
            return old;
        }

        /** Compares indexed positions.
         @param left First iterator.
         @param right Second iterator.
         @return Whether both identify the same record position and input.
        */
        friend bool operator==(iterator const& left, iterator const& right) noexcept {
            return left.records_.data() == right.records_.data() &&
                   left.parent_.input.data() == right.parent_.input.data() &&
                   left.position_ == right.position_;
        }
    };

    /** Constructs an empty view descriptor. */
    basic_indexed_view() = default;

    /** Returns the first checked position in constant time.
     @return An iterator independent of this descriptor's lifetime.
    */
    [[nodiscard]] iterator begin() const noexcept { return {parent_, records_, 0}; }

    /** Returns the common checked end position in constant time.
     @return The end iterator.
    */
    [[nodiscard]] iterator end() const noexcept { return {parent_, records_, records_.size()}; }

    /** Returns the number of completely checked records.
     @return The constant-time element or pair count.
    */
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }
};

/** Default-capacity checked array range. */
using indexed_array_view = basic_indexed_array_view<default_traits>;
/** Default-capacity checked map range. */
using indexed_map_view = basic_indexed_map_view<default_traits>;
/** Default-capacity checked map entry. */
using checked_entry_view = basic_checked_entry_view<default_traits>;

}  // namespace webcpp::data_formats::cbor::views

namespace webcpp::data_formats::cbor::detail {

/** Private mutation/construction bridge for caller-owned index records. */
struct index_access {
    /** Borrows an array's immutable descriptor during index construction. */
    template <class Traits>
    static view_descriptor<Traits> const& state(views::basic_array_view<Traits> const& range) {
        return range.state_;
    }

    /** Borrows a map's immutable descriptor during index construction. */
    template <class Traits>
    static view_descriptor<Traits> const& state(views::basic_map_view<Traits> const& range) {
        return range.state_;
    }

    /** Accesses caller-owned mutable index records. */
    static std::span<views::index_record> records(views::index_workspace& workspace) {
        return workspace.records_;
    }

    /** Records validated extents without storing process-specific payload
     * pointers. */
    static void assign(views::index_record& record, header first, std::size_t first_length,
                       header second, std::size_t second_length) {
        record.first_ = first;
        record.first_length_ = first_length;
        record.second_ = second;
        record.second_length_ = second_length;
    }

    /** Publishes an index only after construction succeeded completely. */
    template <class Traits, bool Map>
    static views::basic_indexed_view<Traits, Map> view(
        view_descriptor<Traits> parent, std::span<views::index_record const> records) {
        return views::basic_indexed_view<Traits, Map>(parent, records);
    }
};

/** Builds or measures one immediate-child index while validating all
 * descendants. */
template <class Traits, bool Map>
class index_builder {
    /** Recognized parent with inherited limits. */
    view_descriptor<Traits> parent_;
    /** Explicit output records, unused for a measuring pass. */
    std::span<views::index_record> records_;
    /** Whether records are written or only counted. */
    bool measure_{};
    /** Shared work budget, including the recognized parent header. */
    traversal_state work_;
    /** Next physical input position. */
    std::size_t position_{};
    /** Completely checked records. */
    std::size_t count_{};

    /** One checked child's header and complete extent. */
    struct checked_child {
        /** Recognized header metadata. */
        header value{};
        /** Complete encoded length. */
        std::size_t length{};
    };

    /** Adds the parent's ancestry and current child position. */
    [[nodiscard]] basic_diagnostic<Traits> located(basic_diagnostic<Traits> error,
                                                   path_kind relation) const {
        auto prefix = parent_.ancestry;
        prefix.append({relation, count_});
        return prefix_path(error, prefix);
    }

    /** Checks one child's complete structure and UTF-8 with the shared operation
     * budget. */
    basic_result<checked_child, Traits> child(path_kind relation) {
        const auto value = read_header<Traits>(parent_.input, position_, parent_.options, work_);
        if (!value) {
            return located(value.error(), relation);
        }
        structural_scanner<Traits> scanner(parent_.input, parent_.options, {}, work_,
                                           parent_.depth + 1);
        const auto end = scanner.run(*value);
        if (!end) {
            return located(end.error(), relation);
        }
        position_ = *end;
        return checked_child{*value, *end - value->start};
    }

    /** Checks a map entry's value after its key; an array element has no second child. */
    basic_result<checked_child, Traits> second_child() {
        if constexpr (Map) {
            return child(path_kind::map_value);
        } else {
            return checked_child{};
        }
    }

    /** Recognizes an allowed parent end without treating EOF as success. */
    [[nodiscard]] bool complete() const noexcept {
        if (!parent_.value.indefinite) {
            return count_ == parent_.value.argument;
        }
        return position_ < parent_.input.size() && parent_.input[position_] == 0xff;
    }

public:
    /** Binds one construction or measuring pass. */
    index_builder(view_descriptor<Traits> parent, std::span<views::index_record> records,
                  bool measure)
        : parent_(parent),
          records_(records),
          measure_(measure),
          work_{parent.value.tag_count + 1},
          position_(parent.value.payload) {}

    /** Returns the exact record count only after all children pass validation. */
    basic_result<std::size_t, Traits> run() {
        while (!complete()) {
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            if (count_ == static_cast<std::size_t>((std::numeric_limits<std::ptrdiff_t>::max)())) {
                return prefix_path(failure<Traits>(errc::size_limit, error_stage::resource),
                                   parent_.ancestry);
            }
            if (!measure_ && count_ == records_.size()) {
                return prefix_path(
                    failure<Traits>(errc::workspace_too_small, error_stage::resource),
                    parent_.ancestry);
            }
            const auto first = child(Map ? path_kind::map_key : path_kind::array_element);
            if (!first) {
                return first.error();
            }
            const auto second = second_child();
            if (!second) {
                return second.error();
            }
            if (!measure_) {
                index_access::assign(records_[count_], first->value, first->length, second->value,
                                     second->length);
            }
            ++count_;
        }
        return count_;
    }
};

/** Constructs an index without publishing partially written records on failure.
 */
template <class Traits, bool Map>
inline basic_result<views::basic_indexed_view<Traits, Map>, Traits> build_index(
    view_descriptor<Traits> parent, views::index_workspace& workspace) {
    const auto records = index_access::records(workspace);
    index_builder<Traits, Map> builder(parent, records, false);
    const auto count = builder.run();
    if (!count) {
        return count.error();
    }
    return index_access::view<Traits, Map>(parent, records.first(*count));
}

}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor::views {

/** Builds a checked array index using caller-owned records.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param workspace Exclusive construction storage, borrowed by the returned view.
 @return A checked forward range or a validation/storage diagnostic.
*/
template <class Traits>
inline basic_result<basic_indexed_array_view<Traits>, Traits> basic_array_view<Traits>::indexed(
    index_workspace& workspace) const {
    return detail::build_index<Traits, false>(state_, workspace);
}

/** Builds a checked map index using caller-owned records.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param workspace Exclusive construction storage, borrowed by the returned view.
 @return A checked pair range or a validation/storage diagnostic.
*/
template <class Traits>
inline basic_result<basic_indexed_map_view<Traits>, Traits> basic_map_view<Traits>::indexed(
    index_workspace& workspace) const {
    return detail::build_index<Traits, true>(state_, workspace);
}

/** Counts array records while validating structure and descendant UTF-8.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param array The borrowed array to measure.
 @return Required typed records or an owned diagnostic.
*/
template <class Traits>
[[nodiscard]] inline basic_result<std::size_t, Traits> measure_index(
    basic_array_view<Traits> const& array) {
    detail::index_builder<Traits, false> builder(detail::index_access::state(array), {}, true);
    return builder.run();
}

/** Counts map records while validating keys, values and descendant UTF-8.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param map The borrowed map to measure.
 @return Required typed records or an owned diagnostic.
*/
template <class Traits>
[[nodiscard]] inline basic_result<std::size_t, Traits> measure_index(
    basic_map_view<Traits> const& map) {
    detail::index_builder<Traits, true> builder(detail::index_access::state(map), {}, true);
    return builder.run();
}

}  // namespace webcpp::data_formats::cbor::views

// The standard explicitly permits enable_borrowed_range specializations for
// program-defined types.
// NOLINTNEXTLINE(bugprone-std-namespace-modification,cert-dcl58-cpp)
namespace std::ranges {

/** Indexed iterators retain descriptors independently of their range object's
 lifetime.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Map Whether the range yields map entries.
*/
template <class Traits, bool Map>
inline constexpr bool
    enable_borrowed_range<webcpp::data_formats::cbor::views::basic_indexed_view<Traits, Map>> =
        true;

}  // namespace std::ranges

#endif  // WEBCPP_DATA_FORMATS_CBOR_VIEWS_INDEX_HPP
