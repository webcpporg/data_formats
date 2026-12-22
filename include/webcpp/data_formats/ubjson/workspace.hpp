// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_WORKSPACE_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_WORKSPACE_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/types.hpp>

#include <webcpp/wire/event.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace webcpp::data_formats::ubjson {

/** One slot of nesting storage per simultaneously open container.

    The token machine initializes a slot before use; its contents are
    private bookkeeping.
*/
struct parser_frame {
    /** Elements or pairs still expected by a counted container. */
    std::uint64_t remaining{};
    /** Completed elements or pairs. */
    std::uint64_t count{};
    /** Offset of the container's first byte. */
    std::size_t begin{};
    /** `[` or `{`. */
    marker kind{};
    /** The optimized element type, or `marker::none`. */
    marker type{};
    /** A count was declared. */
    bool counted{};
    /** An object key arrived and its value is pending. */
    bool awaiting_value{};
    /** The container itself is a typed element without its opening marker. */
    bool typed{};
    /** Where the container sits in its parent. */
    wire::position where{};
};

/** Caller storage for nesting, disjoint from the input.

    A machine bound to a workspace never allocates for nesting and reports
    workspace_exhausted when a document nests deeper than the span. Keep the
    span alive for the lifetime of the parser, cursor or index build.
*/
struct parser_workspace {
    /** One slot per open array or object. */
    std::span<parser_frame> frames{};
};

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_WORKSPACE_HPP
