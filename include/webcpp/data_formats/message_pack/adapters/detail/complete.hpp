// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_DETAIL_COMPLETE_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_DETAIL_COMPLETE_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/detail/sized_output.hpp>
#include <webcpp/data_formats/message_pack/adapters/binding.hpp>
#include <webcpp/data_formats/message_pack/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/encoder.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/timestamp.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace webcpp::data_formats::message_pack::adapters::detail {

/** Count or write one general-profile root. The native encoder owns deterministic order. */
template <bool Writing, text_policy Text>
class complete_output : public data_formats::detail::sized_output<Writing> {
    using base = data_formats::detail::sized_output<Writing>;
    encode_options const& options_;

    bool scalar(format f, std::uint64_t bits) {
        std::array<std::byte, 9> bytes{};
        auto const n = message_pack::detail::scalar_head(bytes, f, bits);
        return this->put(byte_view(bytes.data(), n));
    }

    bool head(kind k, std::uint64_t size, std::int8_t type = 0) {
        if (size > UINT32_MAX) {
            return this->overflow();
        }
        auto const f = message_pack::detail::minimal_sized(k, size, options_.compatibility);
        std::array<std::byte, 6> bytes{};
        auto const n = message_pack::detail::make_head(bytes, f, size, type);
        return this->put(byte_view(bytes.data(), n));
    }

    bool container(kind k, std::size_t size) {
        if (size > UINT32_MAX) {
            return this->overflow();
        }
        return this->open() && head(k, size);
    }

    bool text(std::string_view s) { return head(kind::str, s.size()) && this->put(as_bytes(s)); }

    bool checked_text(std::string_view value) {
        // In opaque mode the native encoder checks the length before
        // optional validation. Strict bindings validate at the Wire boundary.
        if constexpr (Text == text_policy::opaque) {
            if (value.size() > UINT32_MAX) {
                return this->overflow();
            }
        }
        if ((Text == text_policy::utf8 || options_.validate_utf8) &&
            !message_pack::detail::valid_utf8(as_bytes(value))) {
            return false;
        }
        return text(value);
    }

public:
    /** Apply the output and nesting budgets to this pass. */
    complete_output(encode_options const& options, std::span<std::uint8_t> out)
        : base(options.max_output_bytes, options.max_depth, out), options_(options) {}

    /** Open a record of the given field count. */
    bool begin_record(std::size_t n) { return container(kind::map, n); }

    /** Open an array with a known length. */
    bool begin_sequence(std::optional<std::size_t> n) { return n && container(kind::array, *n); }

    /** Open a map with a known number of entries. */
    bool begin_map(std::optional<std::size_t> n) { return n && begin_record(*n); }

    /** Wire resolved this field at compile time. Only opaque names can still need validation. */
    template <class Layout, std::size_t Index>
    bool static_field() {
        constexpr auto key = Layout::declared[Index];
        if constexpr (Text == text_policy::opaque) {
            return checked_text(key);
        } else {
            return text(key);
        }
    }

    /** Write a dynamic key using the same rules as a value. */
    template <class K>
    bool map_key(K const& key) {
        return leaf(key);
    }

    /** Write a scalar or its native binary representation. */
    template <class T>
    bool leaf(T const& value) {
        if constexpr (std::same_as<T, bool>) {
            return scalar(value ? format::bool_true : format::bool_false, 0);
        } else if constexpr (integer_leaf<T>) {
            // Promote signed bytes as integers so negative values keep their sign.
            auto const bits = static_cast<std::uint64_t>(+value);
            return scalar(message_pack::detail::minimal_integer(value < 0, bits), bits);
        } else if constexpr (std::same_as<T, float>) {
            return scalar(format::float32, std::bit_cast<std::uint32_t>(value));
        } else if constexpr (std::same_as<T, double>) {
            return scalar(format::float64, std::bit_cast<std::uint64_t>(value));
        } else if constexpr (std::same_as<T, std::string>) {
            return checked_text(value);
        } else if constexpr (std::same_as<T, std::vector<std::byte>>) {
            if (value.size() > UINT32_MAX) {
                return this->overflow();
            }
            return !options_.compatibility && head(kind::bin, value.size()) && this->put(value);
        } else {
            static_assert(std::same_as<T, message_pack::timestamp>);
            auto const payload = encode_timestamp(value);
            return payload && head(kind::ext, payload->data().size(), timestamp_type) &&
                   this->put(payload->data());
        }
    }
};

/** Use the ordinary encoder whenever it must compare encoded keys. */
template <bool Writing, text_policy Text, class T>
std::optional<std::size_t> complete_pass(encode_options const& options, T const& value,
                                         std::span<std::uint8_t> out = {}) {
    if (options.profile != encoding_profile::general) {
        return std::nullopt;
    }
    using pass_writer = complete_output<Writing, Text>;
    return pass_writer::template run<output_binding<Text>>(value, pass_writer(options, out));
}

}  // namespace webcpp::data_formats::message_pack::adapters::detail

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_DETAIL_COMPLETE_HPP
