// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_CODECS_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_CODECS_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/codecs.hpp>
#include <webcpp/data_formats/bencode/adapters/parser_for.hpp>
#include <webcpp/data_formats/bencode/serializer.hpp>
#include <webcpp/wire/output.hpp>

#include <concepts>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string_view>

namespace webcpp::data_formats::bencode {

/** Strict, whole-document binary format for the optional WebCPP Codecs integration. */
struct format {
    /** Public identifier for this format. */
    static constexpr std::string_view name = "bencode";
    /** Apply the same logical budgets to both directions. */
    bencode::limits limits{};
    /** Require one complete document for typed reading. */
    framing mode = framing::document;
    /** Require canonical input for typed reading. */
    parsing_mode policy = parsing_mode::strict;
};

namespace adapters::detail {
namespace adl {
/** Hide the automatic overload during lookup of application cursors.

    A custom cursor can use the automatic cursor type with a different source.
*/
void bencode_cursor() = delete;

/** Whether the application supplies a cursor by argument-dependent lookup. */
template <class T>
concept custom_cursor = requires(T const& x) { bencode_cursor(x); };
}  // namespace adl

// Use the same unqualified call as serializer::reset. An ADL overload for
// an otherwise described record must also control the exact size calculation.
/** Serializable type whose cursor also accepts a counting writer. */
template <class T>
concept countable = serializable<T> && requires(T const& x, decltype(bencode_cursor(x))& cursor,
                                                encoder<count_sink>& writer) {
    { cursor(writer) } -> std::same_as<result<void>>;
};

/** Select the same application cursor used by the serializer. */
template <countable T>
auto counting_cursor(T const& x) {
    return bencode_cursor(x);
}
}  // namespace adapters::detail

}  // namespace webcpp::data_formats::bencode

namespace webcpp::codecs {

/** Convert a scalar, described record, sequence or map.

    The source must remain unchanged through sizing and writing. Its storage
    must be disjoint from the output. Allocator and application exceptions
    propagate. A custom encoder cursor must be repeatable for both the counting
    and pull writers. Decoding additionally requires an owning, constructible
    target. A failed owning read exposes no partial target. A direct read
    can leave partially updated fields.
    @tparam T A supported application type or a source with a repeatable cursor.
*/
template <class T>
    requires data_formats::bencode::adapters::detail::countable<T>
struct value_codec<data_formats::bencode::format, T> {
    /** Bencode always produces octets. */
    static constexpr output_kind output = output_kind::bytes;

private:
    // The automatic traversal needs no suspended state or erased callback.
    static constexpr bool direct = data_formats::bencode::adapters::detail::source<T> &&
                                   !data_formats::bencode::adapters::detail::adl::custom_cursor<T>;

    template <class Sink>
    static result<std::size_t> write(data_formats::bencode::format const& fmt, T const& x,
                                     Sink& sink) {
        namespace be = data_formats::bencode;
        be::encoder writer(sink, be::serialize_options{fmt.limits});
        be::adapters::detail::wire_writer<decltype(writer)> out{writer};
        if (wire::write_direct<be::adapters::detail::wire_binding>(x, out) && writer.done()) {
            return writer.bytes_written();
        }
        // All refusals are sticky in the native encoder.
        auto const status = writer.finish();
        if (!status && status.error().code == be::errc::insufficient_buffer) {
            return error::output_too_small;
        }
        return be::make_error_code(status ? be::errc::invalid_state : status.error().code);
    }

    // Count through the same encoder as the complete write.
    [[nodiscard]] static result<std::size_t> measure(data_formats::bencode::format const& fmt,
                                                     T const& x) {
        data_formats::bencode::count_sink count;
        if constexpr (direct) {
            return write(fmt, x, count);
        } else {
            data_formats::bencode::encoder writer(
                count, data_formats::bencode::serialize_options{fmt.limits});
            // countable admits a cursor whose call operator is not const: a custom cursor may
            // keep its position in its own members.
            // NOLINTNEXTLINE(misc-const-correctness)
            auto cursor = data_formats::bencode::adapters::detail::counting_cursor(x);
            while (!writer.done()) {
                auto const before = count.bytes_written();
                auto const r = cursor(writer);
                if (!r && r.error().code != data_formats::bencode::errc::success) {
                    return data_formats::bencode::make_error_code(r.error().code);
                }
                // All operations, including an empty byte string, emit a marker.
                if (!r || count.bytes_written() == before) {
                    return data_formats::bencode::make_error_code(
                        data_formats::bencode::errc::invalid_state);
                }
            }
            return count.bytes_written();
        }
    }

public:
    /** Measure the exact output size with a counting sink.
        @param fmt Bencode wire budgets.
        @param x Stable application source.
        @return The exact size, SIZE_MAX on a size refusal or zero on any other failure.
    */
    static std::size_t encoded_size(data_formats::bencode::format const& fmt, T const& x) {
        auto n = measure(fmt, x);
        if (n) {
            return *n;
        }
        if (n.error() == data_formats::bencode::errc::size_limit_exceeded ||
            n.error() == data_formats::bencode::errc::output_limit_exceeded) {
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            return (std::numeric_limits<std::size_t>::max)();
        }
        return 0;
    }

    /** Write into a span without assuming a previous size check.
        @param fmt Bencode wire budgets.
        @param x Stable application source.
        @param out Output storage disjoint from the source.
        @return The written count or a Bencode or Codecs error.
    */
    [[nodiscard]] static result<std::size_t> encode(data_formats::bencode::format const& fmt,
                                                    T const& x, std::span<std::uint8_t> out) {
        if (out.empty()) {
            // No valid Bencode document is empty. Recover a sizing failure.
            auto const n = measure(fmt, x);
            if (!n) {
                return n.error();
            }
            return error::output_too_small;
        }
        data_formats::bencode::serializer writer;
        writer.reset(std::addressof(x), data_formats::bencode::serialize_options{fmt.limits});
        boost::system::error_code ec;
        auto const bytes = writer.read(reinterpret_cast<char*>(out.data()), out.size(), ec);
        if (ec) {
            return ec;
        }
        if (!writer.done()) {
            return error::output_too_small;
        }
        return bytes.size();
    }

    /** Write an automatically mapped root after a successful exact count.
        @param fmt Unchanged Bencode wire budgets.
        @param x Stable source used for sizing.
        @param out Disjoint storage for the exact nonzero byte count.
        @return The written count or a Bencode or Codecs error.
    */
    [[nodiscard]] static result<std::size_t> encode_preflighted(
        data_formats::bencode::format const& fmt, T const& x, std::span<std::uint8_t> out)
        requires direct
    {
        data_formats::bencode::span_sink sink(std::as_writable_bytes(out));
        return write(fmt, x, sink);
    }

    /** Read a complete value directly into existing storage.

        A failure may leave partially updated fields. The destination remains reusable.
        @param fmt Format settings.
        @param input Complete input disjoint from the destination.
        @param value Destination with its original allocator.
        @return Success or the first error.
    */
    [[nodiscard]] static result<void> decode_into(data_formats::bencode::format const& fmt,
                                                  std::span<std::uint8_t const> input, T& value)
        requires data_formats::bencode::adapters::detail::destination<T>
    {
        boost::system::error_code ec;
        data_formats::bencode::adapters::detail::read_complete(
            value, data_formats::bencode::as_text(std::as_bytes(input)), ec,
            data_formats::bencode::parse_options{
                .limits = fmt.limits,
                .mode = fmt.mode,
                .policy = fmt.policy,
            });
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
    [[nodiscard]] static result<T> decode(data_formats::bencode::format const& fmt,
                                          std::span<std::uint8_t const> input)
        requires data_formats::bencode::adapters::detail::destination<T> &&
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
#endif
