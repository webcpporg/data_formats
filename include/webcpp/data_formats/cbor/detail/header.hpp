// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_HEADER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_HEADER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/diagnostic.hpp>
#include <webcpp/data_formats/cbor/options.hpp>

#include <limits>

namespace webcpp::data_formats::cbor::detail {

/** Operation-local work accounting shared by every nested scan. */
struct traversal_state {
    /** Number of examined initial data-item bytes, including tags and chunks. */
    std::uint64_t examined{};
};

/** Recognized wire header without any borrowed parser-state reference. */
struct header {
    /** Untagged structural kind. */
    kind type{};
    /** Untagged major type. */
    std::uint8_t major{};
    /** Untagged additional information. */
    std::uint8_t additional{};
    /** Exact unsigned header argument or floating payload bits. */
    std::uint64_t argument{};
    /** Initial byte including leading tags. */
    std::size_t start{};
    /** Initial byte of the untagged header. */
    std::size_t type_offset{};
    /** First payload byte after the untagged header. */
    std::size_t payload{};
    /** Leading tag count. */
    std::size_t tag_count{};
    /** Whether the header selects an indefinite length. */
    bool indefinite{};

    /** Returns the preserved IEEE payload of a recognized floating header. */
    [[nodiscard]] float_bits floating() const noexcept {
        auto width = float_width::binary64;
        if (additional == 25) {
            width = float_width::binary16;
        } else if (additional == 26) {
            width = float_width::binary32;
        }
        return {.width = width, .bits = argument};
    }

    /** Returns the declared container or string count, absent when indefinite. */
    [[nodiscard]] std::optional<std::uint64_t> declared_size() const noexcept {
        return indefinite ? std::nullopt : std::optional<std::uint64_t>(argument);
    }
};

/** Checks runtime requests against fixed capacities before observing input. */
template <class Traits>
inline basic_result<void, Traits> check_read_options(read_options const& options,
                                                     std::size_t input_size) {
    if (options.max_depth.value_or(Traits::max_depth) > Traits::max_depth ||
        options.max_tags_per_item.value_or(Traits::max_tags_per_item) > Traits::max_tags_per_item) {
        return failure<Traits>(errc::invalid_options, error_stage::resource);
    }
    if (input_size > options.max_input_bytes) {
        return failure<Traits>(errc::size_limit, error_stage::resource, 0, 0);
    }
    return {};
}

/** Maps a legal major-type and simple header to its structural kind. */
inline kind header_kind(header const& value) noexcept {
    switch (value.major) {
        case 0: return kind::unsigned_integer;
        case 1: return kind::negative_integer;
        case 2: return kind::byte_string;
        case 3: return kind::text_string;
        case 4: return kind::array;
        case 5: return kind::map;
        default: break;
    }
    if (value.additional >= 25) {
        return kind::floating_point;
    }
    if (value.additional == 20 || value.additional == 21) {
        return kind::boolean;
    }
    if (value.additional == 22) {
        return kind::null;
    }
    if (value.additional == 23) {
        return kind::undefined;
    }
    return kind::simple;
}

/** Returns a layered input's sticky mapping failure, absent for contiguous spans. */
template <class Traits, class Input>
inline basic_diagnostic<Traits> const* input_error(Input const& input) noexcept {
    if constexpr (requires { input.error(); }) {
        return input.error();
    } else {
        return nullptr;
    }
}

/** Stops unbounded byte comparisons when a layered projection exhausts its budget. */
template <class Input>
inline bool input_failed(Input const& input) noexcept {
    if constexpr (requires { input.error(); }) {
        return input.error() != nullptr;
    } else {
        return false;
    }
}

/** Split the initial byte of an available head at its physical position. */
inline header initial_header(std::uint8_t first, std::size_t position) noexcept {
    header value{};
    value.start = position;
    value.type_offset = position;
    value.payload = position + 1;
    value.major = first >> 5U;
    value.additional = first & 0x1fU;
    value.indefinite = value.additional == 31;
    return value;
}

/** Read the argument of a definite head, without allocating a diagnostic.
    Reject reserved, indefinite and truncated heads. A layered input retains
    its own first failure for the caller to report.
*/
template <class Input>
inline bool read_definite_argument(Input const& input, header& value) {
    if (value.additional < 24) {
        value.argument = value.additional;
        return true;
    }
    if (value.additional > 27) {
        return false;
    }
    const std::size_t count = std::size_t{1} << (value.additional - 24U);
    if (count > input.size() - value.payload) {
        return false;
    }
    for (std::size_t i = 0; i < count; ++i) {
        value.argument = (value.argument << 8U) | input[value.payload++];
        if (input_failed(input)) {
            return false;
        }
    }
    return true;
}

/** Decodes one initial header, leaving leading-tag aggregation to its caller. */
template <class Traits, class Input>
inline basic_result<header, Traits> read_wire_header(Input const& input, std::size_t position,
                                                     read_options const& options,
                                                     traversal_state& state) {
    if (auto const* error = input_error<Traits>(input)) {
        return *error;
    }
    if (position >= input.size()) {
        return failure<Traits>(errc::unexpected_eof, error_stage::syntax, input.size(), position);
    }
    if (state.examined >= options.max_items) {
        return failure<Traits>(errc::size_limit, error_stage::resource, position, position);
    }
    ++state.examined;
    auto value = initial_header(input[position], position);
    if (auto const* error = input_error<Traits>(input)) {
        return *error;
    }
    if (value.additional >= 28 && value.additional <= 30) {
        return failure<Traits>(errc::reserved_additional_info, error_stage::syntax, position,
                               position);
    }
    if (value.indefinite && (value.major < 2 || value.major > 5)) {
        return failure<Traits>(
            value.major == 7 ? errc::unexpected_break : errc::invalid_indefinite_length,
            error_stage::syntax, position, position);
    }
    if (!value.indefinite && !read_definite_argument(input, value)) {
        if (auto const* error = input_error<Traits>(input)) {
            return *error;
        }
        return failure<Traits>(errc::unexpected_eof, error_stage::syntax, input.size(), position);
    }
    if (value.major == 7 && value.additional == 24 && value.argument < 32) {
        return failure<Traits>(errc::invalid_simple_value, error_stage::syntax, position, position);
    }
    value.type = header_kind(value);
    return value;
}

/** Recognizes a complete leading tag chain and one structural header, never its descendants. */
template <class Traits, class Input>
inline basic_result<header, Traits> read_header(Input const& input, std::size_t position,
                                                read_options const& options,
                                                traversal_state& state) {
    const auto configuration = check_read_options<Traits>(options, input.size());
    if (!configuration) {
        return configuration.error();
    }
    const std::size_t start = position;
    std::size_t tags = 0;
    for (;;) {
        auto value = read_wire_header<Traits>(input, position, options, state);
        if (!value) {
            auto error = value.error();
            error.item_offset = start;
            return error;
        }
        if (value->major != 6) {
            value->start = start;
            value->tag_count = tags;
            if ((value->major == 2 || value->major == 3) && !value->indefinite &&
                // NOLINTNEXTLINE(readability-redundant-parentheses)
                (value->argument > (std::numeric_limits<std::size_t>::max)() ||
                 value->argument > options.max_string_bytes)) {
                return failure<Traits>(errc::size_limit, error_stage::resource, value->type_offset,
                                       start);
            }
            return *value;
        }
        if (tags >= options.max_tags_per_item.value_or(Traits::max_tags_per_item)) {
            return failure<Traits>(errc::tag_limit, error_stage::resource, position, start);
        }
        ++tags;
        position = value->payload;
    }
}

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_HEADER_HPP
