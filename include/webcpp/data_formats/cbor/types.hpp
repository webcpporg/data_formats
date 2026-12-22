// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_TYPES_HPP
#define WEBCPP_DATA_FORMATS_CBOR_TYPES_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace webcpp::data_formats::cbor {

/** Immutable borrowed encoded bytes. */
using bytes_view = std::span<std::uint8_t const>;
/** Caller-owned writable byte storage. */
using writable_bytes = std::span<std::uint8_t>;

/** The structural kind of a value after its leading tags. */
enum class kind {
    /** Major type zero. */ unsigned_integer,
    /** Major type one. */ negative_integer,
    /** Binary payload. */ byte_string,
    /** UTF-8 payload. */ text_string,
    /** Ordered values. */ array,
    /** Ordered key/value pairs. */ map,
    /** A boolean value. */ boolean,
    /** The null value. */ null,
    /** The undefined value. */ undefined,
    /** IEEE binary floating point. */ floating_point,
    /** An otherwise unassigned legal simple value. */ simple,
};

/** An exact CBOR integer, including negative two to the sixty-fourth power. */
struct integer {
    /** Selects the mathematical value -1-argument when true. */
    bool negative{};
    /** The unsigned encoded argument. */
    std::uint64_t argument{};
};

/** The width of an IEEE encoded floating-point payload. */
enum class float_width {
    /** Sixteen encoded bits. */ binary16,
    /** Thirty-two encoded bits. */ binary32,
    /** Sixty-four encoded bits. */ binary64,
};

/** Raw floating-point representation without loading a signaling NaN. */
struct float_bits {
    /** The meaningful payload width. */
    float_width width{};
    /** The payload in the low bits, with unused bits zero. */
    std::uint64_t bits{};
};

/** Selects an indefinite-length encoding. */
struct indefinite_t {};

/** The indefinite-length selector. */
inline constexpr indefinite_t indefinite{};

/** Fixed storage capacities for the default bounded implementation. */
struct default_traits {
    /** Maximum simultaneously open container or embedded levels. */
    static constexpr std::size_t max_depth = 64;
    /** Maximum leading tags on one data item. */
    static constexpr std::size_t max_tags_per_item = 64;
    /** Maximum retained root-most diagnostic path components. */
    static constexpr std::size_t diagnostic_path_capacity = 16;
};

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_TYPES_HPP
