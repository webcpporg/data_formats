// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_CODECS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_CODECS_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/detail/compact.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/detail/complete.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/handler.hpp>
#include <webcpp/data_formats/cbor/codecs.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>

#include <webcpp/wire/project.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace webcpp::data_formats::cbor::adapters::detail {

/** Whether a format's value_traits mapping exists for T in either direction.

    Such a type keeps its value_traits codec: the Wire codec never competes.
    @tparam Format A configured CBOR format.
    @tparam T The value type.
*/
template <class Format, class T>
concept has_value_traits = cbor::detail::format_writable<Format, T> ||
                           value_readable<T, basic_value_reader<typename Format::traits_type>,
                                          typename Format::context_type>;

/** A value converted by codecs through the Wire mapping.
    @tparam Format A configured CBOR format.
    @tparam T The value type.
*/
template <class Format, class T>
concept wire_codec_value =
    configured_format<Format> && wire_source<T> && !has_value_traits<Format, T>;

/** The projection policy of a context: its `projection` member when it has one. */
template <class Context>
wire::project_options projection_of(Context const& context) noexcept {
    if constexpr (requires {
                      { context.projection } -> std::convertible_to<wire::project_options>;
                  }) {
        return context.projection;
    } else {
        static_cast<void>(context);
        return {};
    }
}

/** Whether complete validation asks for checks the parser does not make. */
inline bool extra_validation(validation_options const& checks) noexcept {
    return checks.known_tags || checks.unique_keys != key_equivalence::none ||
           (checks.profile && *checks.profile != encoding_profile::general);
}

/** Append to caller storage, including a stateful allocator, without retaining pointers. */
template <class Traits, class Allocator>
struct vector_sink {
    /** The operation owns rollback of any tail written before an error. */
    std::vector<std::uint8_t, Allocator>& target;

    /** Accept one complete header or payload. */
    [[nodiscard]] basic_result<void, Traits> write(bytes_view bytes) const {
        if (bytes.size() > target.max_size() - target.size()) {
            return cbor::detail::failure<Traits>(errc::size_limit, error_stage::resource);
        }
        if (bytes.size() == 1) {
            target.push_back(bytes.front());
        } else if (!bytes.empty()) {
            target.insert(target.end(), bytes.begin(), bytes.end());
        }
        return {};
    }
};

/** Direct writes use a schema-bound encoder for the general profile.
    Deterministic maps still require the native byte capture and key ordering.
*/
template <class Format, class T, class Sink>
basic_result<std::size_t, typename Format::traits_type> write_root(Format const& format,
                                                                   T const& value, Sink sink) {
    using traits = Format::traits_type;
    auto const options = format.encode_settings();
    if (options.profile == encoding_profile::general) {
        complete_encoder<traits, Sink> encoder(sink, options);
        return encoder.encode(value);
    }
    basic_encoder<Sink, traits> encoder(std::move(sink), options, format.key_workspace());
    auto const written = adapters::write(encoder, value);
    if (!written) {
        return written.error();
    }
    return encoder.finish();
}

/** Count and check one complete root without publishing diagnostics. */
template <class Format, class T>
basic_result<std::size_t, typename Format::traits_type> count_wire_value(Format const& format,
                                                                         T const& value) {
    using traits = Format::traits_type;
    return write_root(format, value, basic_counting_sink<traits>{});
}

}  // namespace webcpp::data_formats::cbor::adapters::detail

namespace webcpp::codecs {

/** Convert a Wire source or destination through its CBOR mapping.

    Selected for described records, sequences, maps and leaves of the Wire
    binding that have no value_traits specialization for the format; a type
    with value_traits in either direction keeps that codec. encode counts
    with the encoder's profile and key workspace, then writes into the
    preflighted span. decode validates further only when the format asks for
    tags, unique keys or a deterministic profile, then parses the single root
    directly into a fresh value without an index; trailing bytes fail. A
    context member `projection` convertible to wire::project_options selects
    the policy for unknown record keys. Every failure is reported to the
    format with its location, then reduced to its code.
    @tparam Format The configured CBOR format.
    @tparam T The application type.
*/
template <data_formats::cbor::configured_format Format, class T>
    requires data_formats::cbor::adapters::detail::wire_codec_value<Format, T>
struct value_codec<Format, T> {
    /** CBOR is a binary representation. */
    static constexpr output_kind output = output_kind::bytes;

    /** Report the exact size without touching a diagnostic collector.
        @param format Profile, limits and key workspace.
        @param value Stable source.
        @return The size, SIZE_MAX for a size refusal, or zero for another failure.
    */
    static std::size_t encoded_size(Format const& format, T const& value) {
        if (auto const result =
                data_formats::cbor::adapters::detail::compact_pass<false>(format, value)) {
            return *result;
        }
        auto const size = data_formats::cbor::adapters::detail::count_wire_value(format, value);
        if (size) {
            return *size;
        }
        return size.error().code ==
                       data_formats::cbor::make_error_code(data_formats::cbor::errc::size_limit)
                   // NOLINTNEXTLINE(readability-redundant-parentheses)
                   ? (std::numeric_limits<std::size_t>::max)()
                   : 0;
    }

    /** Write one complete root into caller output after an exact count.
        @param format Profile, limits, key workspace and collectors.
        @param value Stable source.
        @param output_buffer Output disjoint from the source and the key workspace.
        @return Bytes written, or the native code after the diagnostic was reported.
    */
    static result<std::size_t> encode(Format const& format, T const& value,
                                      std::span<std::uint8_t> output_buffer) {
        using traits = Format::traits_type;
        auto const size = data_formats::cbor::adapters::detail::count_wire_value(format, value);
        if (!size) {
            format.report(size.error());
            return size.error().code;
        }
        if (*size > output_buffer.size()) {
            auto const error = data_formats::cbor::detail::failure<traits>(
                data_formats::cbor::errc::output_too_small,
                data_formats::cbor::error_stage::output);
            format.report(error);
            return error.code;
        }
        return encode_preflighted(format, value, output_buffer.first(*size));
    }

    /** Write after a successful exact count on this source and format.
        @param format Unchanged profile, limits, key workspace and collectors.
        @param value The same stable source used for sizing.
        @param output_buffer Disjoint storage for the exact, nonzero encoded size.
        @return Bytes written, or the reported native error code.
    */
    static result<std::size_t> encode_preflighted(Format const& format, T const& value,
                                                  std::span<std::uint8_t> output_buffer) {
        using traits = Format::traits_type;
        if (auto const size = data_formats::cbor::adapters::detail::compact_pass<true>(
                format, value, output_buffer)) {
            return *size;
        }
        auto const written = data_formats::cbor::adapters::detail::write_root(
            format, value, data_formats::cbor::basic_span_sink<traits>{output_buffer});
        if (!written) {
            format.report(written.error());
            return written.error().code;
        }
        return *written;
    }

    /** Append a root in one traversal for Codecs' growable destinations.
        @tparam Allocator The allocator used by the destination vector.
        @param format Profile, limits, key workspace and collectors.
        @param value Stable source disjoint from the vector.
        @param target Vector disjoint from the workspace. Codecs owns rollback.
        @return Number of appended bytes, or the conversion error.
    */
    template <class Allocator>
    static result<std::size_t> encode_append(Format const& format, T const& value,
                                             std::vector<std::uint8_t, Allocator>& target) {
        namespace cbor = data_formats::cbor;
        using traits = Format::traits_type;
        using sink = cbor::adapters::detail::vector_sink<traits, Allocator>;
        auto const written = cbor::adapters::detail::write_root(format, value, sink{target});
        if (!written) {
            // The exact path maps the sizing sentinel before publishing an error.
            if (written.error().code == cbor::make_error_code(cbor::errc::size_limit)) {
                return error::input_too_long;
            }
            format.report(written.error());
            return written.error().code;
        }
        return *written;
    }

    /** Write for a composed size calculation without reporting.
        @param format Profile, limits and key workspace.
        @param value Stable source.
        @param output_buffer Intermediate storage.
        @return Bytes written or the native code.
    */
    static result<std::size_t> encode_for_size(Format const& format, T const& value,
                                               std::span<std::uint8_t> output_buffer) {
        data_formats::cbor::detail::sizing_format<Format> const silent{format};
        return value_codec<decltype(silent), T>::encode(silent, value, output_buffer);
    }

    /** Read a complete value directly into existing storage.

        A failure may leave partially updated fields. The destination remains reusable.
        @param format Format settings.
        @param input_bytes Complete input disjoint from the destination.
        @param value Destination with its original allocator.
        @return Success or the first error.
    */
    [[nodiscard]] static result<void> decode_into(Format const& format,
                                                  std::span<std::uint8_t const> input_bytes,
                                                  T& value)
        requires data_formats::cbor::adapters::wire_destination<T>
    {
        using traits = Format::traits_type;
        if (data_formats::cbor::adapters::detail::extra_validation(format.validation_settings())) {
            auto const valid = data_formats::cbor::views::validate<traits>(
                input_bytes, format.read_settings(), format.validation_settings());
            if (!valid) {
                format.report(valid.error());
                return valid.error().code;
            }
        }
        auto const parsed = data_formats::cbor::adapters::detail::parse_typed<traits>(
            value, input_bytes, format.read_settings(),
            data_formats::cbor::adapters::detail::projection_of(format.get_context()));
        if (!parsed) {
            format.report(parsed.error());
            return parsed.error().code;
        }
        return {};
    }

    /** Read one complete value and publish it only on success.
        @param format Format settings.
        @param input_bytes Complete input.
        @return The decoded value or the first error.
    */
    [[nodiscard]] static result<T> decode(Format const& format,
                                          std::span<std::uint8_t const> input_bytes)
        requires data_formats::cbor::adapters::wire_destination<T> &&
                 std::default_initializable<T> && std::move_constructible<T>
    {
        T value{};
        if (auto const status = decode_into(format, input_bytes, value); !status) {
            return status.error();
        }
        return value;
    }
};

}  // namespace webcpp::codecs

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_CODECS_HPP
