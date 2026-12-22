// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_VIEWS_CONTAINER_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_VIEWS_CONTAINER_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <ranges>
#include <webcpp/data_formats/bencode/views/value.hpp>

namespace webcpp::data_formats::bencode::views {

namespace detail {
/** Builds self-contained cursor pairs without referring to a temporary range. */
class traversal_range {
public:
    /** Iterates only the subtree of the selected parent, excluding the parent. */
    template <traversal mode>
    static auto from(value_view parent) noexcept {
        auto const first = parent.pos.step();
        auto const end = parent.pos.next();
        return std::ranges::subrange(cursor<mode>{first, end.current},
                                     cursor<mode>{end, end.current});
    }
};
}  // namespace detail

/** Iterates array elements or object values and excludes object keys.
 @param parent The indexed item, possibly a scalar.
 @return A borrowed forward range, empty for a scalar.
*/
[[nodiscard]] inline auto children(value_view parent) noexcept {
    return detail::traversal_range::from<detail::traversal::children>(parent);
}

/** Visits child values recursively in preorder by stepping along the table.
 @param parent The item whose children and later descendants to visit.
 @return A borrowed forward range of values, excluding keys and the root.
*/
[[nodiscard]] inline auto descendants(value_view parent) noexcept {
    return detail::traversal_range::from<detail::traversal::descendants>(parent);
}

/** Exposes an object's entries as its original range. */
inline constexpr auto entries = std::views::all;
/** Projects object keys with the standard pair projection. */
inline constexpr auto keys = std::views::keys;
/** Projects object values with the standard pair projection. */
inline constexpr auto values = std::views::values;
/** Lazily retains only integers from a range of owning or borrowed values. */
inline constexpr auto integers =
    std::views::filter([](auto const& item) { return item.is_integer(); });
/** Lazily retains only byte strings. */
inline constexpr auto byte_strings =
    std::views::filter([](auto const& item) { return item.is_byte_string(); });
/** Lazily retains only array nodes. */
inline constexpr auto arrays = std::views::filter([](auto const& item) { return item.is_array(); });
/** Lazily retains only object nodes. */
inline constexpr auto objects =
    std::views::filter([](auto const& item) { return item.is_object(); });
/** Projects indexed nodes onto byte spans without changing their spelling. */
inline constexpr auto encoded_values =
    std::views::transform([](auto const& item) { return item.encoded_bytes(); });

}  // namespace webcpp::data_formats::bencode::views

#endif  // WEBCPP_DATA_FORMATS_BENCODE_VIEWS_CONTAINER_HPP
