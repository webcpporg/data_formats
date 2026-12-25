// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_CODECS_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_CODECS_HPP

// The optional WebCPP Codecs integration (target /webcpp/data_formats//message_pack_codecs).

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/adapters/binding.hpp>
#include <webcpp/data_formats/message_pack/adapters/detail/complete.hpp>
#include <webcpp/data_formats/message_pack/adapters/parser_for.hpp>
#include <webcpp/data_formats/message_pack/encoder.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/serializer.hpp>
#include <webcpp/data_formats/message_pack/sink.hpp>

#include <webcpp/codecs.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/project.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string_view>

namespace webcpp::data_formats::message_pack::formats {

/** MessagePack as a Codecs format: one complete root per conversion.

    The same reader budgets, encoder options and mapping policy apply to
    every value converted with it.
    @tparam Text How std::string treats the bytes of a str.
*/
template <text_policy Text = text_policy::utf8>
struct basic_message_pack_t {
    /** The format's name. */
    static constexpr std::string_view name = "message_pack";
    /** Budgets and policies of decoding. */
    parse_options reading{};
    /** Profile, policies and budgets of encoding. */
    encode_options writing{};
    /** Policy for record keys a destination does not describe. */
    wire::project_options mapping{};
};

/** MessagePack whose std::string values must be UTF-8. */
using message_pack_t = basic_message_pack_t<>;

/** The format with default options: `codecs::encode(formats::message_pack, value)`. */
inline constexpr message_pack_t message_pack{};

}  // namespace webcpp::data_formats::message_pack::formats

namespace webcpp::data_formats::message_pack::adapters::detail {

/** Count the bytes of one root and check it, without storing anything.
    @tparam Text How std::string treats the bytes of a str.
    @tparam T Source type.
    @param options Encoder options.
    @param value Stable source.
    @return The exact size, or the first failure.
*/
template <text_policy Text, wire_source<Text> T>
boost::system::result<std::size_t> count_value(encode_options const& options, T const& value) {
    count_sink counter;
    encoder writer(counter, options);
    if (auto const written = adapters::write<Text>(writer, value); !written) {
        return written.error();
    }
    if (auto const complete = writer.finish(); !complete) {
        return complete.error();
    }
    return writer.bytes_written();
}

}  // namespace webcpp::data_formats::message_pack::adapters::detail

namespace webcpp::codecs {

/** Convert a Wire source or destination through its MessagePack mapping.

    Sizing and writing into the preflighted span use the same direct
    traversal. The pull serializer handles unmeasured spans. The decoder
    parses the single root directly into a fresh value without an index,
    with the format's budgets and mapping policy, so trailing bytes fail.
    A destination may be insertable without knowing its size. Only
    encoding requires every sequence and map to supply a count.
    Codecs reports input_too_long for a saturated size and output_too_small for
    a short span. Native MessagePack errors retain their original codes.
    @tparam Text How std::string treats the bytes of a str.
    @tparam T The application type.
*/
template <data_formats::message_pack::text_policy Text, class T>
    requires data_formats::message_pack::adapters::wire_source<T, Text> ||
             data_formats::message_pack::adapters::wire_destination<T, Text>
struct value_codec<data_formats::message_pack::formats::basic_message_pack_t<Text>, T> {
    /** The format type. */
    using format_type = data_formats::message_pack::formats::basic_message_pack_t<Text>;

    /** MessagePack is a binary representation. */
    static constexpr output_kind output = output_kind::bytes;

    /** The exact size of the encoding.
        @param fmt Encoder options.
        @param value Stable source.
        @return The size, SIZE_MAX for a refusal of the size, or zero for another failure.
    */
    static std::size_t encoded_size(format_type const& fmt, T const& value)
        requires data_formats::message_pack::adapters::wire_source<T, Text>
    {
        if (auto const n = data_formats::message_pack::adapters::detail::complete_pass<false, Text>(
                fmt.writing, value)) {
            return *n;
        }
        auto const n =
            data_formats::message_pack::adapters::detail::count_value<Text>(fmt.writing, value);
        if (n) {
            return *n;
        }
        if (n.error() == data_formats::message_pack::errc::output_limit_exceeded ||
            n.error() == data_formats::message_pack::errc::length_overflow) {
            // The parentheses keep <windows.h>'s max macro from expanding.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            return (std::numeric_limits<std::size_t>::max)();
        }
        return 0;
    }

    /** Write one complete root into the preflighted span.
        @param fmt Encoder options.
        @param value Stable source.
        @param out Output disjoint from the source.
        @return Bytes written, or the MessagePack or Codecs error.
    */
    [[nodiscard]] static result<std::size_t> encode(format_type const& fmt, T const& value,
                                                    std::span<std::uint8_t> out)
        requires data_formats::message_pack::adapters::wire_source<T, Text>
    {
        if (out.empty()) {
            // Every MessagePack root takes at least one byte: report a sizing failure first.
            auto const n =
                data_formats::message_pack::adapters::detail::count_value<Text>(fmt.writing, value);
            if (!n) {
                return n.error();
            }
            return error::output_too_small;
        }
        data_formats::message_pack::basic_serializer<Text> writer;
        writer.reset(std::addressof(value), fmt.writing);
        boost::system::error_code ec;
        auto const bytes = writer.read(std::as_writable_bytes(out), ec);
        if (ec) {
            return ec;
        }
        if (!writer.done()) {
            // A full buffer can leave steps that write nothing, such as the
            // end of a map: one more read finishes them or proves the output short.
            std::array<std::byte, 1> probe{};
            auto const more = writer.read(std::span<std::byte>(probe), ec);
            if (ec) {
                return ec;
            }
            if (!more.empty() || !writer.done()) {
                return error::output_too_small;
            }
        }
        return bytes.size();
    }

    /** Write the same root directly after Codecs has checked its exact size.
        @param fmt Unchanged format and options.
        @param value Stable source used for sizing.
        @param out Disjoint storage for the exact nonzero byte count.
        @return Bytes written, or the first encoding error.
    */
    [[nodiscard]] static result<std::size_t> encode_preflighted(format_type const& fmt,
                                                                T const& value,
                                                                std::span<std::uint8_t> out)
        requires data_formats::message_pack::adapters::wire_source<T, Text>
    {
        namespace mp = data_formats::message_pack;
        if (auto const n =
                mp::adapters::detail::complete_pass<true, Text>(fmt.writing, value, out)) {
            return *n;
        }
        mp::span_sink sink(std::as_writable_bytes(out));
        mp::encoder writer(sink, fmt.writing);
        if (auto const written = mp::adapters::write<Text>(writer, value); !written) {
            if (written.error() == wire::errc::insufficient_buffer) {
                return error::output_too_small;
            }
            return written.error();
        }
        if (auto const complete = writer.finish(); !complete) {
            return complete.error();
        }
        return writer.bytes_written();
    }

    /** Read a complete value directly into existing storage.

        A failure may leave partially updated fields. The destination remains reusable.
        @param fmt Format settings.
        @param input Complete input disjoint from the destination.
        @param value Destination with its original allocator.
        @return Success or the first error.
    */
    [[nodiscard]] static result<void> decode_into(format_type const& fmt,
                                                  std::span<std::uint8_t const> input, T& value)
        requires data_formats::message_pack::adapters::wire_destination<T, Text>
    {
        boost::system::error_code ec;
        data_formats::message_pack::adapters::detail::read_complete<Text>(
            value, std::as_bytes(input), ec, fmt.reading, fmt.mapping);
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
    [[nodiscard]] static result<T> decode(format_type const& fmt,
                                          std::span<std::uint8_t const> input)
        requires data_formats::message_pack::adapters::wire_destination<T, Text> &&
                 std::default_initializable<T> && std::move_constructible<T>
    {
        T value{};
        if (auto const status = decode_into(fmt, input, value); !status) {
            return status.error();
        }
        return value;
    }
};

}  // namespace webcpp::codecs

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_CODECS_HPP
