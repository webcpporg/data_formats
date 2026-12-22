// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_OPTIONS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_OPTIONS_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/types.hpp>

#include <limits>
#include <optional>

namespace webcpp::data_formats::cbor {

/** Explicit wire encoding requirements. */
enum class encoding_profile {
    /** General CBOR with minimal integer arguments and preserved float bits. */ general,
    /** RFC 8949 core deterministic ordering and preferred encodings. */ rfc8949_core_deterministic,
    /** RFC 8949 length-first map ordering and preferred encodings. */ rfc8949_length_first,
};

/** Independent per-traversal resource limits. */
struct read_options {
    /** Maximum container/embedded depth, absent for the traits capacity. */
    std::optional<std::size_t> max_depth{};
    /** Maximum leading tags, absent for the traits capacity. */
    std::optional<std::size_t> max_tags_per_item{};
    /** Maximum physical input length accepted by an operation. */
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    std::size_t max_input_bytes = (std::numeric_limits<std::size_t>::max)();
    /** Maximum concatenated payload length of a string. */
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    std::size_t max_string_bytes = (std::numeric_limits<std::size_t>::max)();
    /** Maximum examined data-item headers, including tags. */
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    std::uint64_t max_items = (std::numeric_limits<std::uint64_t>::max)();
};

/** Explicit equality used by duplicate-key validation. */
enum class key_equivalence {
    /** Preserve keys without asserting uniqueness. */ none,
    /** Require text keys and compare their complete valid UTF-8 content. */ text,
    /** Compare complete encoded bytes including tags. */ encoded,
};

/** Additional checks beyond mandatory structural validity. */
struct validation_options {
    /** Validate every encoded text chunk as UTF-8. */
    bool utf8 = true;
    /** Validate the supported tag set, leaving unknown tags opaque. */
    bool known_tags{};
    /** The selected duplicate-key equivalence. */
    key_equivalence unique_keys{};
    /** Optional explicit deterministic profile. */
    std::optional<encoding_profile> profile{};
};

/** Encoding policy and bounded resource limits. */
struct encode_options {
    /** General or a named deterministic profile. */
    encoding_profile profile{};
    /** Maximum open container depth, absent for the traits capacity. */
    std::optional<std::size_t> max_depth{};
    /** Maximum leading tags, absent for the traits capacity. */
    std::optional<std::size_t> max_tags_per_item{};
    /** Maximum total emitted bytes. */
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    std::size_t max_output_bytes = (std::numeric_limits<std::size_t>::max)();
    /** Maximum concatenated string payload bytes. */
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    std::size_t max_string_bytes = (std::numeric_limits<std::size_t>::max)();
};

/** Caller-owned arena for simultaneous deterministic map-key encodings. */
struct encoding_workspace {
    /** Exclusive mutable key storage for one encoding operation. */
    writable_bytes key_bytes{};
};

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_OPTIONS_HPP
