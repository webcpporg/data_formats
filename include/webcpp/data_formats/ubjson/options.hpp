// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_OPTIONS_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_OPTIONS_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <cstddef>

namespace webcpp::data_formats::ubjson {

/** Logical budgets of one input root, checked before any allocation or advance.

    Element and value budgets count logical elements, never payload bytes:
    an optimized container of null or boolean values has no payload at all,
    so its declared count is charged against these budgets when its header
    is read.
*/
struct limits {
    /** Maximum number of simultaneously open containers; zero admits scalars only. */
    std::size_t max_depth = 64;
    /** Maximum input bytes of one root, including no-op bytes before it. */
    std::size_t max_document_size = std::size_t{64} * 1024 * 1024;
    /** Maximum payload bytes of one string or object key. */
    std::size_t max_string_size = std::size_t{64} * 1024 * 1024;
    /** Maximum text bytes of one high-precision number. */
    std::size_t max_number_size = 4096;
    /** Maximum elements of one array, or pairs of one object, declared or present. */
    std::size_t max_container_elements = std::size_t{1} << 24U;
    /** Maximum values and keys of one root, including the root and every typed element. */
    std::size_t max_values = std::size_t{1} << 24U;
};

/** How a cursor frames its stable input. */
enum class framing {
    /** Exactly one root; only no-op bytes may follow it. */
    single,
    /** Zero or more consecutive roots, with no-op bytes allowed between them. */
    sequence,
};

/** Options of the parser, the cursor and the views. */
struct parse_options {
    /** Budgets of each root. */
    ubjson::limits limits{};
    /** Initial record estimate of a growable index; zero selects automatic growth.

        The estimate is capped by the input size. It never limits growth. */
    std::size_t initial_index_capacity = 0;
};

/** What the encoder does with infinite and NaN floating values.

    Draft 12 encodes infinity as null, which loses the value. The default
    refuses the value, so nothing is changed silently.
*/
enum class non_finite {
    /** Refuse the value with unsupported_value. */
    reject,
    /** Write the IEEE bits unchanged with d or D, which decoders accept. */
    preserve,
    /** Write Z for infinity, as the specification says, and for NaN: lossy. */
    null,
};

/** Options of the encoder. */
struct encode_options {
    /** Maximum number of simultaneously open containers. */
    std::size_t max_depth = 64;
    /** Maximum bytes written for one root. */
    std::size_t max_output_size = std::size_t{64} * 1024 * 1024;
    /** Policy for infinite and NaN values. */
    ubjson::non_finite non_finite = non_finite::reject;
};

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_OPTIONS_HPP
