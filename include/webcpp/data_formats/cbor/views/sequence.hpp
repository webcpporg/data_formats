// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VIEWS_SEQUENCE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VIEWS_SEQUENCE_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/views/container.hpp>

namespace webcpp::data_formats::cbor::views {

/** A lazy sequence of consecutive roots with independent error-aware traversals.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_sequence_view {
    /** Immutable bytes and options, without eager header recognition. */
    detail::view_descriptor<Traits> state_{};

public:
    /** Binds borrowed input without parsing it.
     @param input Immutable encoded roots.
     @param options Per-traversal resource limits.
    */
    basic_sequence_view(bytes_view input, read_options options) : state_{input, {}, options} {}

    /** Prepares the first root, configuration error or normal end.
     @return An independent lazy sequence iterator.
    */
    [[nodiscard]] basic_traversal_iterator<Traits, false, true> begin() const {
        return basic_traversal_iterator<Traits, false, true>(state_);
    }

    /** Constructs a nonparsing end marker.
     @return The end sentinel.
    */
    [[nodiscard]] item_sentinel end() const noexcept { return {}; }
};

/** Default-capacity sequence descriptor. */
using sequence_view = basic_sequence_view<default_traits>;

/** Binds consecutive CBOR roots without observing input in the factory.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param input Immutable borrowed encoded bytes.
 @param options Per-traversal limits, checked on first advancement.
 @return A sequence whose first error is yielded as an element.
*/
template <class Traits = default_traits>
inline basic_sequence_view<Traits> sequence(bytes_view input, read_options options = {}) {
    return {input, options};
}

/** Refuses sequence descriptors borrowing temporary owning ranges.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Range The rejected owning contiguous range.
 @param input The rejected temporary.
 @param options Per-traversal limits.
*/
template <class Traits = default_traits, class Range>
    requires(std::ranges::contiguous_range<Range> && !std::ranges::borrowed_range<Range>)
basic_sequence_view<Traits> sequence(Range&& input, read_options options = {}) = delete;

}  // namespace webcpp::data_formats::cbor::views

#endif  // WEBCPP_DATA_FORMATS_CBOR_VIEWS_SEQUENCE_HPP
