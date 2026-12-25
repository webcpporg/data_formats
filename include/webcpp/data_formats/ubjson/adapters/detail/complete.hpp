// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_DETAIL_COMPLETE_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_DETAIL_COMPLETE_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/detail/sized_output.hpp>
#include <webcpp/data_formats/ubjson/adapters/binding.hpp>
#include <webcpp/data_formats/ubjson/detail/number.hpp>
#include <webcpp/data_formats/ubjson/detail/utf8.hpp>
#include <webcpp/data_formats/ubjson/encoder.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>
#include <webcpp/wire/schema.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace webcpp::data_formats::ubjson::adapters::detail {

/** Unsized ranges use the native writer, which supplies their closing markers. */
struct counted_binding : wire_binding {
    /** Require a count for every source range. */
    static constexpr bool sized_ranges_only = true;
};

/** Count or write a root whose containers all carry their own counts. */
template <bool Writing>
class complete_output : public data_formats::detail::sized_output<Writing> {
    using base = data_formats::detail::sized_output<Writing>;
    encode_options const& options_;

    bool container(marker m, std::size_t size, bool binary = false) {
        if (size > INT64_MAX || !this->open()) {
            return false;
        }
        ubjson::detail::token head;
        head.put(m);
        if (binary) {
            head.put(marker::type);
            head.put(marker::uint8);
        }
        head.put(marker::count);
        head.length(size);
        return this->put(head.view());
    }

    bool text(marker m, std::string_view s) {
        if (s.size() > INT64_MAX) {
            return false;
        }
        ubjson::detail::token head;
        if (m != marker::none) {
            head.put(m);
        }
        head.length(s.size());
        return this->put(head.view()) && this->put(as_bytes(s));
    }

    bool scalar(marker m, std::uint64_t bits = 0) {
        ubjson::detail::token head;
        head.put(m);
        head.put_bits(payload_size(m), bits);
        return this->put(head.view());
    }

    template <class T>
    bool floating(T value) {
        if (!std::isfinite(value)) {
            if (options_.non_finite == non_finite::reject) {
                return false;
            }
            if (options_.non_finite == non_finite::null) {
                return scalar(marker::null);
            }
        }
        if constexpr (std::same_as<T, float>) {
            return scalar(marker::float32, std::bit_cast<std::uint32_t>(value));
        } else {
            return scalar(marker::float64, std::bit_cast<std::uint64_t>(value));
        }
    }

public:
    /** Apply the output and nesting budgets to this pass. */
    complete_output(encode_options const& options, std::span<std::uint8_t> out)
        : base(options.max_output_size, options.max_depth, out), options_(options) {}

    /** Open a record of the given field count. */
    bool begin_record(std::size_t n) { return container(marker::object_begin, n); }

    /** Open an array with a known length. */
    bool begin_sequence(std::optional<std::size_t> n) {
        return n && container(marker::array_begin, *n);
    }

    /** Open a map with a known number of entries. */
    bool begin_map(std::optional<std::size_t> n) { return n && begin_record(*n); }

    /** Wire already checked the resolved field name as UTF-8. */
    template <class Layout, std::size_t Index>
    bool static_field() {
        return text(marker::none, Layout::declared[Index]);
    }

    /** Write the length and UTF-8 bytes of an object key. */
    bool map_key(std::string const& s) {
        return ubjson::detail::check_utf8(as_bytes(s)) == ubjson::detail::no_error &&
               text(marker::none, s);
    }

    /** Write a scalar or its native binary representation. */
    template <class T>
    bool leaf(T const& value) {
        if constexpr (std::same_as<T, bool>) {
            return scalar(value ? marker::boolean_true : marker::boolean_false);
        } else if constexpr (std::same_as<T, std::byte>) {
            return scalar(marker::uint8, std::to_integer<std::uint8_t>(value));
        } else if constexpr (integer_leaf<T>) {
            if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(std::int64_t)) {
                if (value > INT64_MAX) {
                    std::array<char, 20> digits{};
                    auto const n = ubjson::detail::spell_unsigned(value, digits.data());
                    return text(marker::high_precision, std::string_view(digits.data(), n));
                }
            }
            // Promote signed bytes as integers so negative values keep their sign.
            auto const v = static_cast<std::int64_t>(+value);
            return scalar(minimal_integer_marker(v), static_cast<std::uint64_t>(v));
        } else if constexpr (float_leaf<T>) {
            return floating(value);
        } else if constexpr (std::same_as<T, std::string>) {
            return ubjson::detail::check_utf8(as_bytes(value)) == ubjson::detail::no_error &&
                   text(marker::string, value);
        } else {
            static_assert(binary_leaf<T>);
            return container(marker::array_begin, value.size(), true) && this->put(value) &&
                   this->end_sequence();
        }
    }
};

/** Use the direct native writer for any schema with an unsized range. */
template <bool Writing, class T>
std::optional<std::size_t> complete_pass(encode_options const& options, T const& value,
                                         std::span<std::uint8_t> out = {}) {
    if constexpr (wire::source_for<T, counted_binding>) {
        using pass_writer = complete_output<Writing>;
        return pass_writer::template run<counted_binding>(value, pass_writer(options, out));
    } else {
        return std::nullopt;
    }
}

}  // namespace webcpp::data_formats::ubjson::adapters::detail

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_DETAIL_COMPLETE_HPP
