// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_CODECS_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_CODECS_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/adapters/binding.hpp>
#include <webcpp/data_formats/ubjson/adapters/detail/complete.hpp>
#include <webcpp/data_formats/ubjson/adapters/parser_for.hpp>
#include <webcpp/data_formats/ubjson/encoder.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/serializer.hpp>
#include <webcpp/data_formats/ubjson/sink.hpp>

#include <webcpp/codecs.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/output.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string_view>

namespace webcpp::data_formats::ubjson {

/** Strict, whole-root UBJSON for the optional WebCPP Codecs integration. */
struct format {
    /** Public identifier of the format. */
    static constexpr std::string_view name = "ubjson";
    /** Input budgets of decode. */
    ubjson::limits limits{};
    /** Output budgets and the non-finite policy of encode. */
    encode_options output{};
    /** How to handle unknown record keys. */
    wire::project_options mapping{};
};

namespace adapters::detail {

/** Count or write a complete root without a suspended traversal.
    @tparam T Source type.
    @tparam Sink Counting or bounded byte sink.
    @param fmt Output options.
    @param value Stable source.
    @param sink Destination for the encoder.
    @return The exact byte count, or the encoder's first failure.
*/
template <source T, byte_sink Sink>
boost::system::result<std::size_t> write_root(format const& fmt, T const& value, Sink sink) {
    encoder<Sink> out(sink, fmt.output);
    wire_writer<encoder<Sink>> writer{out};
    if (!wire::write_direct<wire_binding>(value, writer)) {
        return out.error();
    }
    if (!out.done()) {
        return make_error_code(errc::invalid_state);
    }
    return out.bytes_written();
}

/** Measure a root with the same checks as a complete write. */
template <source T>
boost::system::result<std::size_t> count_encoding(format const& fmt, T const& value) {
    return write_root(fmt, value, count_sink{});
}

}  // namespace adapters::detail

}  // namespace webcpp::data_formats::ubjson

namespace webcpp::codecs {

/** Convert a scalar, described record, sequence or map through UBJSON.

    Sizing and writing into a preflighted span use the same direct traversal.
    The pull serializer handles unmeasured spans. The decoder parses
    exactly one root directly into a fresh value without
    building an index and rejects trailing bytes. The source must stay
    unchanged between sizing and writing and be disjoint from the output.
    Allocator and application exceptions propagate.
    @tparam T A UBJSON source; decoding also needs a destination.
*/
template <class T>
    requires data_formats::ubjson::adapters::source<T>
struct value_codec<data_formats::ubjson::format, T> {
    /** UBJSON produces octets. */
    static constexpr output_kind output = output_kind::bytes;

    /** Measure the exact output size.
        @param fmt Output options.
        @param x Stable source.
        @return The size, SIZE_MAX when the output budget refuses it, or zero
        on any other failure.
    */
    static std::size_t encoded_size(data_formats::ubjson::format const& fmt, T const& x) {
        if (auto const n =
                data_formats::ubjson::adapters::detail::complete_pass<false>(fmt.output, x)) {
            return *n;
        }
        auto const n = data_formats::ubjson::adapters::detail::count_encoding(fmt, x);
        if (n) {
            return *n;
        }
        if (n.error() == data_formats::ubjson::errc::output_limit_exceeded) {
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            return (std::numeric_limits<std::size_t>::max)();
        }
        return 0;
    }

    /** Write directly into the span preflighted by Codecs.
        @param fmt Output options.
        @param x Stable source.
        @param out Output storage disjoint from the source.
        @return The written count, or a UBJSON or Codecs error.
    */
    [[nodiscard]] static result<std::size_t> encode(data_formats::ubjson::format const& fmt,
                                                    T const& x, std::span<std::uint8_t> out) {
        if (out.empty()) {
            // No UBJSON root is empty: report a sizing failure, else the short output.
            auto const n = data_formats::ubjson::adapters::detail::count_encoding(fmt, x);
            if (!n) {
                return n.error();
            }
            return error::output_too_small;
        }
        data_formats::ubjson::serializer writer;
        writer.reset(std::addressof(x), fmt.output);
        boost::system::error_code ec;
        auto const bytes = writer.read(std::as_writable_bytes(out), ec);
        if (ec) {
            return ec;
        }
        if (!writer.done()) {
            // Closing a counted container writes nothing, so the root can
            // still have steps after its last byte: run them with a scratch
            // byte, which must stay unused.
            std::array<std::byte, 1> scratch{};
            auto const extra = writer.read(std::span<std::byte>(scratch), ec);
            if (ec) {
                return ec;
            }
            if (!extra.empty() || !writer.done()) {
                return error::output_too_small;
            }
        }
        return bytes.size();
    }

    /** Write a stable source directly after Codecs has checked its exact size.
        @param fmt Unchanged format and options.
        @param x Same source used for sizing.
        @param out Disjoint storage for the exact nonzero byte count.
        @return Bytes written, or the first encoding error.
    */
    [[nodiscard]] static result<std::size_t> encode_preflighted(
        data_formats::ubjson::format const& fmt, T const& x, std::span<std::uint8_t> out) {
        namespace ub = data_formats::ubjson;
        if (auto const n = ub::adapters::detail::complete_pass<true>(fmt.output, x, out)) {
            return *n;
        }
        auto const written =
            ub::adapters::detail::write_root(fmt, x, ub::span_sink(std::as_writable_bytes(out)));
        if (!written) {
            if (written.error() == wire::errc::insufficient_buffer) {
                return error::output_too_small;
            }
            return written.error();
        }
        return *written;
    }

    /** Read a complete value directly into existing storage.

        A failure may leave partially updated fields. The destination remains reusable.
        @param fmt Format settings.
        @param input Complete input disjoint from the destination.
        @param value Destination with its original allocator.
        @return Success or the first error.
    */
    [[nodiscard]] static result<void> decode_into(data_formats::ubjson::format const& fmt,
                                                  std::span<std::uint8_t const> input, T& value)
        requires data_formats::ubjson::adapters::destination<T>
    {
        boost::system::error_code ec;
        data_formats::ubjson::adapters::detail::read_complete(
            value, std::as_bytes(input), ec,
            data_formats::ubjson::parse_options{.limits = fmt.limits}, fmt.mapping);
        if (ec) {
            return ec;
        }
        return {};
    }

    /** Read one complete value and publish it only on success.
        @param fmt Format settings.
        @param input Complete input.
        @return The decoded value or the first error.
    */
    [[nodiscard]] static result<T> decode(data_formats::ubjson::format const& fmt,
                                          std::span<std::uint8_t const> input)
        requires data_formats::ubjson::adapters::destination<T> && std::default_initializable<T> &&
                 std::move_constructible<T>
    {
        T value{};
        if (auto const status = decode_into(fmt, input, value); !status) {
            return status.error();
        }
        return value;
    }
};

}  // namespace webcpp::codecs

#endif  // WEBCPP_DATA_FORMATS_UBJSON_CODECS_HPP
