// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_OPTIONS_HPP
#define WEBCPP_DATA_FORMATS_BSON_OPTIONS_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/types.hpp>

#include <cstddef>
#include <limits>
#include <memory_resource>

namespace webcpp::data_formats::bson {

/** Logical budgets for one root document, separate from the format's own rules.

    The defaults admit every document the format can express except deeper
    nesting than max_depth: BSON lengths are int32, so a document never
    exceeds format_max_size bytes. None of the readers allocates from a
    declared length, so large declared sizes cost nothing until the bytes
    exist. Server policies, such as MongoDB's 16 MiB document size
    (mongodb_max_document_size), are opt-in values of these fields.
*/
struct limits {
    /** Open documents, arrays and code-with-scope values, the root included.

        A code-with-scope value and its scope document count as two levels.
        128 is a power of two above the 100 levels MongoDB servers are
        commonly reported to accept (a server policy not verified here).
        Every reader keeps an explicit stack, so depth never costs native
        stack frames.
    */
    std::size_t max_depth = 128;
    /** Bytes of one root document, its length field and terminator included. */
    std::size_t max_document_size = format_max_size;
    /** Bytes of one element name, its terminator excluded. */
    std::size_t max_key_size = format_max_size;
    /** Content bytes of one string, code, symbol, namespace or regex string. */
    std::size_t max_string_size = format_max_size;
    /** Data bytes of one binary value. */
    std::size_t max_binary_size = format_max_size;
    // The parentheses keep a windows.h max macro from expanding.
    // NOLINTBEGIN(readability-redundant-parentheses)
    /** Elements of one document or array. */
    std::size_t max_elements = (std::numeric_limits<std::size_t>::max)();
    /** Elements of one root document, nested ones included. */
    std::size_t max_total_elements = (std::numeric_limits<std::size_t>::max)();
    // NOLINTEND(readability-redundant-parentheses)
};

/** How readers treat array keys. */
enum class array_key_policy : unsigned char {
    /** Require the keys "0", "1" and so on in sequence, as the specification
        requires; anything else is errc::invalid_array_key. */
    strict,
    /** Accept any valid key in an array and ignore it.

        The elements keep their order and the encoder writes canonical keys
        again: the MongoDB corpus's "degenerate BSON" reading. */
    accept,
};

/** How readers treat the order of regex options. */
enum class regex_option_policy : unsigned char {
    /** Accept any option characters in any order and keep them exactly, as
        the MongoDB corpus requires of decoders. */
    preserve,
    /** Require strictly ascending bytes, as the specification asks writers to
        store them; anything else is errc::unsorted_regex_options. */
    sorted,
};

/** Input options. */
struct parse_options {
    /** Logical budgets. */
    bson::limits limits{};
    /** Array key policy, strict by default. */
    array_key_policy array_keys = array_key_policy::strict;
    /** Regex option order policy, preserving by default. */
    regex_option_policy regex_options = regex_option_policy::preserve;
    /** Initial record estimate for a growable view index, zero for automatic growth. */
    std::size_t initial_index_capacity = 0;
};

/** Output options of the encoder. */
struct encode_options {
    /** Logical budgets for the produced root. */
    bson::limits limits{};
};

/** The order of dynamic map entries on typed output.

    Record fields always follow their declaration order: BSON field order is
    meaningful, so the library never sorts it.
*/
enum class map_order : unsigned char {
    /** The map's own iteration order. */
    iteration,
    /** Keys compared as unsigned bytes, a shorter key first when it is a
        prefix: a deterministic profile for unordered maps. */
    bytewise,
};

/** Output options of the typed writers, the pull serializer and the Codecs adapter. */
struct serialize_options {
    /** Logical budgets for the produced root. */
    bson::limits limits{};
    /** Order of dynamic map entries. */
    bson::map_order maps = map_order::iteration;
    /** Resource of the serializer's sizing plan (one 32-bit length per
        document or array of the output) and of nesting beyond 16 levels;
        null selects std::pmr::get_default_resource(). */
    std::pmr::memory_resource* resource = nullptr;
    /** When not null, receives the exact size of the document as soon as the
        serializer's sizing plan has run, during its first read: an output
        can be allocated, or a length announced, before the bytes follow. */
    std::size_t* planned_size = nullptr;
};

/** Root framing of a cursor over a complete buffer. */
enum class framing : unsigned char {
    /** Exactly one document filling the whole input. */
    single,
    /** Zero or more consecutive documents filling the whole input. */
    sequence,
};

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_OPTIONS_HPP
