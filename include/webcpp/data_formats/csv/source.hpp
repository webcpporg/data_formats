// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_SOURCE_HPP
#define WEBCPP_DATA_FORMATS_CSV_SOURCE_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <concepts>
#include <cstddef>
#include <ranges>
#include <string_view>
#include <type_traits>

namespace webcpp::data_formats::csv {

/** A one-byte element type: a character type or std::byte.
    @tparam T Candidate element type.
*/
template <class T>
concept byte_like =
    std::same_as<T, char> || std::same_as<T, unsigned char> || std::same_as<T, signed char> ||
    std::same_as<T, char8_t> || std::same_as<T, std::byte>;

/** Contiguous, sized input whose storage outlives the range object.

    The cursor and the views borrow such input: an lvalue container, a
    string_view or a span. A temporary owning container is rejected at
    compile time, because the views would outlive its bytes.
    @tparam R Range type.
*/
template <class R>
concept stable_input =
    std::ranges::contiguous_range<R> && std::ranges::sized_range<R> &&
    std::ranges::borrowed_range<R> && byte_like<std::remove_cv_t<std::ranges::range_value_t<R>>>;

/** View stable input as characters without copying or validating it.

    A character array drops one final zero, so that a string literal means
    its characters; every other range keeps all of its bytes.
    @tparam R Stable input type.
    @param input Bytes kept alive and unchanged by the caller.
    @return The same storage as characters.
*/
template <stable_input R>
[[nodiscard]] std::string_view as_text(R&& input) noexcept {
    auto const size = static_cast<std::size_t>(std::ranges::size(input));
    auto const* data = reinterpret_cast<char const*>(std::ranges::data(input));
    constexpr bool literal = std::is_array_v<std::remove_cvref_t<R>> &&
                             std::same_as<std::remove_cv_t<std::ranges::range_value_t<R>>, char>;
    bool const terminated = literal && size != 0 && data[size - 1] == '\0';
    // An empty input keeps its address, so empty slices still point into it.
    return {data, terminated ? size - 1 : size};
}

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_SOURCE_HPP
