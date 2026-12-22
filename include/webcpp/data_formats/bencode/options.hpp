// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_OPTIONS_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_OPTIONS_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/diagnostic.hpp>

namespace webcpp::data_formats::bencode {

/** Logical budgets per root, independent of caller-provided physical storage. */
struct limits {
    /** Maximum number of simultaneously open containers, zero for a scalar root. */
    std::size_t max_depth = 64;
    /** Maximum input bytes consumed by one root, including its markers. */
    std::size_t max_document_size = std::size_t{64} * 1024 * 1024;
    /** Maximum payload bytes in a single string or dictionary key. */
    std::size_t max_string_size = std::size_t{64} * 1024 * 1024;
    /** Maximum bytes in the canonical output, including markers and lengths. */
    std::size_t max_output_size = std::size_t{64} * 1024 * 1024;
    /** Maximum digits in one integer, excluding its sign. */
    std::size_t max_integer_digits = 4096;
    /** Maximum digits in a length field, including any leading zeroes. */
    std::size_t max_length_digits = 20;
    /** Maximum number of values and keys, excluding closing markers. */
    std::size_t max_tokens = 1048576;
    /** Maximum number of immediate children in each array. */
    std::size_t max_array_elements = 262144;
    /** Maximum number of key and value pairs in each dictionary. */
    std::size_t max_dictionary_entries = 262144;
    /** Maximum bytes the encoder retains for key comparisons across open dictionaries. */
    std::size_t max_key_bytes = std::size_t{1024} * 1024;
};

/** A whole document or the first value in a larger frame. */
enum class framing {
    /** Require exactly one root and the end of input. */
    document,
    /** Stop at the first complete root and leave any suffix to the caller. */
    prefix,
};
/** Only inspection may retain a redundant length spelling. */
enum class parsing_mode {
    /** Reject nonminimal lengths as well as invalid values. */
    strict,
    /** Flag redundant length zeroes while still enforcing strict key order. */
    inspect,
};

/** Select input budgets, the root boundary and the spelling policy. */
struct parse_options {
    /** Logical budgets for a single input root. */
    bencode::limits limits{};
    /** Whether a complete root may leave an unconsumed suffix. */
    framing mode = framing::document;
    /** Whether a redundant length spelling fails or is flagged for inspection. */
    parsing_mode policy = parsing_mode::strict;
    /** Initial slot estimate for a growable array or object index.

        Zero selects automatic growth. Each key and each value uses one slot.
        The estimate is capped by the input size and resource limits. It never
        limits growth. Scalar roots, fixed storage and non-index readers ignore it.
    */
    std::size_t initial_index_capacity = 0;
};

/** Configure the canonical writer. */
struct serialize_options {
    /** Logical budgets for a single output root. */
    bencode::limits limits{};
};

}  // namespace webcpp::data_formats::bencode

#endif  // WEBCPP_DATA_FORMATS_BENCODE_OPTIONS_HPP
