// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_SERIALIZER_HPP
#define WEBCPP_DATA_FORMATS_BSON_SERIALIZER_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/adapters/binding.hpp>
#include <webcpp/data_formats/bson/adapters/writer.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/pull_encoder.hpp>

#include <webcpp/wire/output.hpp>
#include <webcpp/wire/serializer.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

namespace webcpp::data_formats::bson {

namespace detail {

/** The BSON description of the shared Wire pull serializer.

    plan() is the checked sizing pass: it traverses the stable source once
    with the pull encoder in planning mode, which validates every operation
    and records every document length in pre-order. The serializer then
    traverses the source a second time to write; a source is a stable,
    repeatable value, never a single-pass stream.
*/
struct serializer_format {
    /** The BSON Wire binding. */
    using binding = adapters::detail::wire_binding;
    /** A document is the only valid BSON root.
        @tparam T Candidate source type.
    */
    template <class T>
    static constexpr bool source = adapters::document_source<T>;

    /** Limits, map order and the resource of the length table. */
    using options_type = serialize_options;
    /** The forward-only encoder over the serializer's packet. */
    using pull_encoder = bson::pull_encoder;

    /** Build the encoder of one root.
        @param packet The serializer's packet.
        @param options Output options.
        @return An encoder that has not planned yet.
    */
    static pull_encoder make_encoder(wire::packet& packet, options_type options) {
        return {packet, options};
    }

    /** The structural writer of both traversals. */
    template <class Encoder>
    using writer = adapters::detail::wire_writer<Encoder>;

    /** The code of a failed writer result.
        @param result A failed result.
        @return Its error code.
    */
    static boost::system::error_code error_of(boost::system::result<void> const& result) {
        return result.error();
    }

    /** Size the whole output before its first byte.
        @tparam T Source type.
        @param value Stable source, unchanged until the serializer is done.
        @param encoder The encoder of this root.
        @param ec Set to the first failure.
    */
    template <class T>
    static void plan(T const& value, pull_encoder& encoder, boost::system::error_code& ec) {
        encoder.begin_plan();
        wire::output_traversal<T, binding> traversal(value);
        writer<pull_encoder> w{.out = encoder};
        do {
            auto const status = traversal(w);
            if (!status) {
                ec = status.error();
                return;
            }
        } while (!traversal.done());
        if (auto const status = encoder.end_plan(); !status) {
            ec = status.error();
        }
    }
};

}  // namespace detail

/** Incrementally write one application value as a BSON document into caller buffers.

    A thin wrapper of webcpp::wire::basic_serializer over the pull encoder.
    reset(&source) binds a described record or a dynamic map (a BSON root is
    always a document; other roots are refused at compile time) and writes
    nothing. The first read() runs the sizing plan, which validates the whole
    source and records every document length; reads then fill caller
    buffers with produced bytes only, may split any token across reads and
    progress with any nonempty buffer. Only one encoder operation is pending
    at a time, with keys, strings and binary data borrowed from the source,
    plus the length table of the plan (one 32-bit entry per document or
    array). The output equals adapters::write into the push encoder.
    serialize_options::planned_size, when set, receives the exact size of
    the document during the first read, before most bytes are produced.

    Zero capacity while output is pending is wire::errc::insufficient_buffer;
    a read before any reset is invalid_state. A failure persists until reset
    and invalidates every byte produced so far. Keep the source alive and
    unchanged until done() or reset: a change between the plan and the write
    is invalid_state. Operations are synchronous and not reentrant.
*/
class serializer {
    wire::basic_serializer<detail::serializer_format> impl_;

public:
    /** An unbound serializer. */
    serializer() = default;
    /** A serializer holds one traversal and is not copyable. */
    serializer(serializer const&) = delete;
    /** A serializer holds one traversal and is not assignable. */
    serializer& operator=(serializer const&) = delete;

    /** Bind a stable source and abandon any previous output; nothing is written.
        @tparam T A described record or a dynamic map.
        @param source Value kept alive and unchanged until completion or reset;
        null unbinds.
        @param options Limits, map order and the plan's resource.
    */
    template <class T>
        requires detail::serializer_format::source<T>
    void reset(T const* source, serialize_options const& options = {}) {
        impl_.reset(source, options);
    }

    /** Whether the bound root has been delivered completely.
        @return True after the final byte, until the next reset.
    */
    [[nodiscard]] bool done() const noexcept { return impl_.done(); }

    /** Produce bytes into a buffer.
        @param buffer Writable storage disjoint from the source.
        @param ec Cleared on success, else the sticky failure.
        @return The filled prefix of the buffer, empty after completion.
    */
    std::span<std::byte> read(std::span<std::byte> buffer, boost::system::error_code& ec) {
        return impl_.read(buffer, ec);
    }

    /** Produce characters into a buffer.
        @param data Writable storage.
        @param n Capacity.
        @param ec Cleared on success, else the sticky failure.
        @return The filled prefix.
    */
    std::string_view read(char* data, std::size_t n, boost::system::error_code& ec) {
        return impl_.read(data, n, ec);
    }

    /** Produce characters into an array.
        @tparam N Capacity.
        @param buf Writable array.
        @param ec Cleared on success, else the sticky failure.
        @return The filled prefix.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the array overload of wire::basic_serializer
    std::string_view read(char (&buf)[N], boost::system::error_code& ec) {
        return impl_.read(buf, N, ec);
    }

#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
    /** Produce bytes, throwing boost::system::system_error on failure.
        @param buffer Writable storage disjoint from the source.
        @return The filled prefix, empty after completion.
    */
    std::span<std::byte> read(std::span<std::byte> buffer) {
        boost::system::error_code ec;
        auto const chunk = impl_.read(buffer, ec);
        if (ec) {
            boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
        }
        return chunk;
    }

    /** Produce characters, throwing boost::system::system_error on failure.
        @param data Writable storage.
        @param n Capacity.
        @return The filled prefix, empty after completion.
    */
    std::string_view read(char* data, std::size_t n) {
        boost::system::error_code ec;
        auto const chunk = impl_.read(data, n, ec);
        if (ec) {
            boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
        }
        return chunk;
    }

    /** Produce characters into an array, throwing on failure.
        @tparam N Capacity.
        @param buf Writable array.
        @return The filled prefix, empty after completion.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the array overload of wire::basic_serializer
    std::string_view read(char (&buf)[N]) {
        return read(buf, N);
    }
#endif
};

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_SERIALIZER_HPP
