// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_CODECS_HPP
#define WEBCPP_DATA_FORMATS_BSON_CODECS_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/codecs.hpp>
#include <webcpp/data_formats/bson/adapters.hpp>
#include <webcpp/data_formats/bson/encoder.hpp>
#include <webcpp/data_formats/bson/sink.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/project.hpp>

#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <memory_resource>
#include <span>
#include <string_view>

namespace webcpp::data_formats::bson {

/** BSON as a WebCPP Codecs format: whole documents, strict reading.

    The same budgets apply in both directions; the reading policies and the
    unknown-key policy select how decode reads.
*/
struct format {
    /** Public identifier of the format. */
    static constexpr std::string_view name = "bson";
    /** Budgets of one document. */
    bson::limits limits{};
    /** Order of dynamic map entries on output. */
    bson::map_order maps = map_order::iteration;
    /** Array key policy on input. */
    array_key_policy array_keys = array_key_policy::strict;
    /** Regex option order policy on input. */
    regex_option_policy regex_options = regex_option_policy::preserve;
    /** Policy for unknown record keys on input. */
    wire::project_options mapping{};
    /** Storage for nested encoder frames when writing and for any forward-only plan.

        The separate size query uses the default resource, preserving this
        resource for writing even when it is a monotonic arena.
    */
    std::pmr::memory_resource* resource = nullptr;
    /** Optional receiver of the exact size when writing starts. */
    std::size_t* planned_size = nullptr;
};

namespace adapters::detail {

/** Count and check one document with the push encoder over a counting sink.
    @param fmt Budgets and map order.
    @param value Stable source.
    @return The exact size, or the first failure.
*/
template <document_source T>
boost::system::result<std::size_t> measure(bson::format const& fmt, T const& value) {
    count_sink count;
    encoder<count_sink> e(count, encode_options{fmt.limits});
    if (auto const r = adapters::write(e, value, fmt.maps); !r) {
        return r.error();
    }
    return count.position();
}

}  // namespace adapters::detail

}  // namespace webcpp::data_formats::bson

namespace webcpp::codecs {

/** Convert a described record or a dynamic map to and from one BSON document.

    encoded_size checks and counts with the push encoder. An exact
    preflighted span lets the same encoder patch the lengths in place,
    without a separate length table. decode parses the single document
    directly into a fresh value, without an index, and fails on trailing
    bytes. The source must stay unchanged between sizing and writing and
    disjoint from the output. Allocation and application exceptions
    propagate. A failed decode exposes no partial value.
    @tparam T A described record or a dynamic map with a BSON mapping.
*/
template <class T>
    requires data_formats::bson::adapters::document_source<T>
struct value_codec<data_formats::bson::format, T> {
    /** BSON is a binary representation. */
    static constexpr output_kind output = output_kind::bytes;
    /** BSON lengths contain zero bytes, so a character array needs an explicit extent. */
    static constexpr bool requires_counted_input = true;

    /** Measure the exact output size.
        @param fmt Budgets and map order.
        @param value Stable source.
        @return The size, SIZE_MAX for a size refusal, or zero for another failure.
    */
    static std::size_t encoded_size(data_formats::bson::format const& fmt, T const& value) {
        auto const n = data_formats::bson::adapters::detail::measure(fmt, value);
        if (n) {
            return *n;
        }
        if (n.error() == data_formats::bson::errc::document_too_large) {
            // The parentheses keep a windows.h max macro from expanding.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            return (std::numeric_limits<std::size_t>::max)();
        }
        return 0;
    }

    /** Write after a successful count on this source and format.
        @param fmt Unchanged budgets and map order.
        @param value The same stable source used for sizing.
        @param out Disjoint storage for the exact, nonempty result.
        @return Bytes written, a BSON error, or output_too_small.
    */
    [[nodiscard]] static result<std::size_t> encode_preflighted(
        data_formats::bson::format const& fmt, T const& value, std::span<std::uint8_t> out) {
        namespace bson = data_formats::bson;
        if (fmt.planned_size != nullptr) {
            *fmt.planned_size = out.size();
        }
        bson::span_sink sink(std::as_writable_bytes(out));
        auto* const resource =
            fmt.resource != nullptr ? fmt.resource : std::pmr::get_default_resource();
        bson::encoder<bson::span_sink> encoder(sink, bson::encode_options{fmt.limits}, resource);
        if (auto const r = bson::adapters::write(encoder, value, fmt.maps); !r) {
            if (r.error() == wire::errc::insufficient_buffer) {
                return error::output_too_small;
            }
            return r.error();
        }
        if (sink.position() != out.size()) {
            return bson::make_error_code(bson::errc::invalid_state);
        }
        return sink.position();
    }

    /** Write a document without requiring a previous size query.
        @param fmt Budgets and map order.
        @param value Stable source.
        @param out Output storage disjoint from the source.
        @return Bytes written, a BSON error, or output_too_small.
    */
    [[nodiscard]] static result<std::size_t> encode(data_formats::bson::format const& fmt,
                                                    T const& value, std::span<std::uint8_t> out) {
        if (out.empty()) {
            // No BSON document is empty: report a sizing failure first.
            auto const n = data_formats::bson::adapters::detail::measure(fmt, value);
            if (!n) {
                return n.error();
            }
            return error::output_too_small;
        }
        data_formats::bson::serializer writer;
        writer.reset(std::addressof(value), data_formats::bson::serialize_options{
                                                .limits = fmt.limits,
                                                .maps = fmt.maps,
                                                .resource = fmt.resource,
                                                .planned_size = fmt.planned_size,
                                            });
        boost::system::error_code ec;
        auto const bytes = writer.read(std::as_writable_bytes(out), ec);
        if (ec) {
            return ec;
        }
        if (!writer.done()) {
            return error::output_too_small;
        }
        return bytes.size();
    }

    /** Read a complete value directly into existing storage.

        A failure may leave partially updated fields. The destination remains reusable.
        @param fmt Format settings.
        @param input Complete input disjoint from the destination.
        @param value Destination with its original allocator.
        @return Success or the first error.
    */
    [[nodiscard]] static result<void> decode_into(data_formats::bson::format const& fmt,
                                                  std::span<std::uint8_t const> input, T& value)
        requires data_formats::bson::adapters::document_destination<T>
    {
        boost::system::error_code ec;
        data_formats::bson::parse_options const options{
            .limits = fmt.limits,
            .array_keys = fmt.array_keys,
            .regex_options = fmt.regex_options,
        };
        data_formats::bson::adapters::detail::read_complete(value, std::as_bytes(input), ec,
                                                            options, fmt.mapping);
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
    [[nodiscard]] static result<T> decode(data_formats::bson::format const& fmt,
                                          std::span<std::uint8_t const> input)
        requires data_formats::bson::adapters::document_destination<T> &&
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

#endif  // WEBCPP_DATA_FORMATS_BSON_CODECS_HPP
