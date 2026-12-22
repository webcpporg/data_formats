// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_CODECS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_CODECS_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/codecs.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>
#include <webcpp/data_formats/cbor/format.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>
#include <webcpp/data_formats/cbor/value_reader.hpp>
#include <webcpp/data_formats/cbor/value_traits.hpp>

namespace webcpp::data_formats::cbor::detail {

/** Borrows a format's policy while suppressing reports from a size-query intermediate write. */
template <class Format>
struct sizing_format {
    /** The unchanged capacity, context and native diagnostic aliases. */
    using traits_type = Format::traits_type;
    /** The unchanged mapping context. */
    using context_type = Format::context_type;
    /** The unchanged owned diagnostic. */
    using diagnostic_type = Format::diagnostic_type;
    /** The transparent format family marker. */
    using format_identity = Format::format_identity;
    /** The unchanged public format name. */
    static constexpr auto name = Format::name;
    /** Borrowed format valid throughout this synchronous sizing pass. */
    Format const& base;

    /** Forwards the concrete mapping context. */
    [[nodiscard]] context_type const& get_context() const noexcept { return base.get_context(); }

    /** Forwards the read policy. */
    [[nodiscard]] read_options const& read_settings() const noexcept {
        return base.read_settings();
    }

    /** Forwards the validation policy. */
    [[nodiscard]] validation_options const& validation_settings() const noexcept {
        return base.validation_settings();
    }

    /** Forwards the encoding policy. */
    [[nodiscard]] encode_options const& encode_settings() const noexcept {
        return base.encode_settings();
    }

    /** Forwards the exclusive map-key workspace. */
    [[nodiscard]] encoding_workspace key_workspace() const noexcept { return base.key_workspace(); }

    /** A size-only pass is not a public conversion. */
    void begin_operation() const noexcept {}

    /** A size-only pass must not publish a native conversion diagnostic. */
    void report(diagnostic_type const& /*unused*/) const noexcept {}
};

/** Concrete counting and writing encoder types preserve each configured format's traits. */
template <class Format>
using counting_encoder =
    basic_encoder<basic_counting_sink<typename Format::traits_type>, typename Format::traits_type>;
/** Concrete span encoder used by the codecs byte-output contract. */
template <class Format>
using output_encoder =
    basic_encoder<basic_span_sink<typename Format::traits_type>, typename Format::traits_type>;

/** Requires both passes of a whole-value encode to support the identical value/context pair. */
template <class Format, class T>
concept format_writable =
    value_writable<T, counting_encoder<Format>, typename Format::context_type> &&
    value_writable<T, output_encoder<Format>, typename Format::context_type>;

/** Counts and validates one complete value without publishing conversion diagnostics. */
template <configured_format Format, class T>
    requires format_writable<Format, T>
basic_result<std::size_t, typename Format::traits_type> count_value(Format const& format,
                                                                    T const& value) {
    using traits = Format::traits_type;
    counting_encoder<Format> encoder(basic_counting_sink<traits>{}, format.encode_settings(),
                                     format.key_workspace());
    const auto written = value_traits<T>::write(encoder, value, format.get_context());
    if (!written) {
        return written.error();
    }
    const auto complete = encoder.finish();
    if (!complete) {
        return complete.error();
    }
    return encoder.bytes_written();
}
}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::codecs {
/** Forwards exactly one public operation entry to the CBOR format adapter stack.
 @tparam Format The concrete configured CBOR format.
*/
template <data_formats::cbor::configured_format Format>
struct operation_entry<Format> {
    /** Clears native collectors without reading input or masking core preflight failures.
     @param format The selected format and its caller-owned collector bindings.
    */
    static void begin(Format const& format) noexcept { format.begin_operation(); }
};

/** Bridges an application value directly through its CBOR value_traits specialization.
 @tparam Format The configured CBOR format and concrete context.
 @tparam T The adapted value, with independently constrained read/write directions.
*/
template <data_formats::cbor::configured_format Format, class T>
struct value_codec<Format, T> {
    /** CBOR is a binary representation. */
    static constexpr output_kind output = output_kind::bytes;

    /** Reports exact size without clearing or publishing a diagnostic collector.
     @param format The configured profile, limits, context and scratch arena.
     @param value The stable value to count.
     @return Exact size, SIZE_MAX for a size refusal, or zero for a content/configuration failure.
    */
    static std::size_t encoded_size(Format const& format, T const& value)
        requires data_formats::cbor::detail::format_writable<Format, T>
    {
        const auto size = data_formats::cbor::detail::count_value(format, value);
        if (size) {
            return *size;
        }
        return size.error().code ==
                       data_formats::cbor::make_error_code(data_formats::cbor::errc::size_limit)
                   // NOLINTNEXTLINE(readability-redundant-parentheses)
                   ? (std::numeric_limits<std::size_t>::max)()
                   : 0;
    }

    /** Validates before writing one complete CBOR value into caller-owned output.
     @param format The configured profile/context and optional diagnostic collectors.
     @param value The stable value to encode.
     @param output_buffer The caller-owned output span, nonoverlapping with input/key scratch.
     @return Bytes written, or the unchanged native error_code after diagnostic capture.
    */
    static result<std::size_t> encode(Format const& format, T const& value,
                                      std::span<std::uint8_t> output_buffer)
        requires data_formats::cbor::detail::format_writable<Format, T>
    {
        using traits = Format::traits_type;
        const auto size = data_formats::cbor::detail::count_value(format, value);
        if (!size) {
            format.report(size.error());
            return size.error().code;
        }
        if (*size > output_buffer.size()) {
            const auto error = data_formats::cbor::detail::failure<traits>(
                data_formats::cbor::errc::output_too_small,
                data_formats::cbor::error_stage::output);
            format.report(error);
            return error.code;
        }
        data_formats::cbor::detail::output_encoder<Format> encoder(
            data_formats::cbor::basic_span_sink<traits>{output_buffer}, format.encode_settings(),
            format.key_workspace());
        const auto written =
            data_formats::cbor::value_traits<T>::write(encoder, value, format.get_context());
        if (!written) {
            format.report(written.error());
            return written.error().code;
        }
        const auto complete = encoder.finish();
        if (!complete) {
            format.report(complete.error());
            return complete.error().code;
        }
        return encoder.bytes_written();
    }

    /** Writes a temporary representation for composed exact-size calculation without reporting.
     @param format The same profile, context and key workspace as the eventual write.
     @param value The stable value being sized.
     @param output_buffer Explicit composition-owned intermediate storage.
     @return The written size or native error code, without collector mutation.
    */
    static result<std::size_t> encode_for_size(Format const& format, T const& value,
                                               std::span<std::uint8_t> output_buffer)
        requires data_formats::cbor::detail::format_writable<Format, T>
    {
        data_formats::cbor::detail::sizing_format<Format> const silent{format};
        return value_codec<decltype(silent), T>::encode(silent, value, output_buffer);
    }

    /** Validates complete input and materializes directly into the selected value type.
     @param format The read/validation policy and concrete DOM storage context.
     @param input_bytes Complete immutable CBOR input.
     @return The adapted value or a native error_code after complete diagnostic capture.
    */
    static result<T> decode(Format const& format, std::span<std::uint8_t const> input_bytes)
        requires data_formats::cbor::value_readable<
            T, data_formats::cbor::basic_value_reader<typename Format::traits_type>,
            typename Format::context_type>
    {
        using traits = Format::traits_type;
        const auto valid = data_formats::cbor::views::validate<traits>(
            input_bytes, format.read_settings(), format.validation_settings());
        if (!valid) {
            format.report(valid.error());
            return valid.error().code;
        }
        data_formats::cbor::basic_value_reader<traits> reader(input_bytes, format.read_settings());
        auto value = data_formats::cbor::value_traits<T>::read(reader, format.get_context());
        if (!value) {
            format.report(value.error());
            return value.error().code;
        }
        const auto complete = reader.finish();
        if (!complete) {
            format.report(complete.error());
            return complete.error().code;
        }
        return std::move(*value);
    }
};
}  // namespace webcpp::codecs
#endif  // WEBCPP_DATA_FORMATS_CBOR_CODECS_HPP
