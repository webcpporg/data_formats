// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_SERIALIZER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_SERIALIZER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>
#include <webcpp/data_formats/cbor/options.hpp>

#include <webcpp/wire/serializer.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/system/error_code.hpp>

#include <span>

namespace webcpp::data_formats::cbor::adapters {

/** A CBOR encoder sink that queues output in the packet of a Wire serializer.

    Header bytes are copied. String payload is borrowed, so the serializer
    never copies a source's strings into hidden storage; the source must stay
    unchanged until the serializer is done or reset.
    @tparam Traits The diagnostic capacity policy.
*/
template <class Traits = default_traits>
struct basic_packet_sink {
    /** The packet owned by the serializer. */
    wire::packet* target{};

    /** Queue a copy of encoded bytes.
        @param bytes Bytes valid during the call.
        @return Success; allocation failures propagate as exceptions.
    */
    [[nodiscard]] basic_result<void, Traits> write(bytes_view bytes) {
        boost::system::error_code ec;
        target->write(std::as_bytes(bytes), ec);
        if (ec) {
            return cbor::detail::failure<Traits>(errc::output_too_small, error_stage::output);
        }
        return {};
    }

    /** Queue a reference to stable payload.
        @param bytes Payload unchanged until the packet delivered it.
        @return Success.
    */
    [[nodiscard]] basic_result<void, Traits> write_borrowed(bytes_view bytes) {
        boost::system::error_code ec;
        target->write_borrowed(std::as_bytes(bytes), ec);
        if (ec) {
            return cbor::detail::failure<Traits>(errc::output_too_small, error_stage::output);
        }
        return {};
    }
};

/** Output options of the pull serializer. */
struct serializer_options {
    /** Profile and output limits. */
    encode_options encoding{};
    /** Key storage required by the deterministic profiles. */
    encoding_workspace workspace{};
};

namespace detail {

/** The CBOR description of the shared Wire pull serializer.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
struct serializer_format {
    /** The CBOR Wire binding. */
    using binding = wire_binding;
    /** Profile, limits and key storage. */
    using options_type = serializer_options;
    /** The CBOR encoder over the serializer's packet. */
    using pull_encoder = basic_encoder<basic_packet_sink<Traits>, Traits>;

    /** Build the encoder of one root. */
    static pull_encoder make_encoder(wire::packet& packet, options_type options) {
        return pull_encoder(basic_packet_sink<Traits>{&packet}, options.encoding,
                            options.workspace);
    }

    /** The structural writer of the shared traversal. */
    template <class Encoder>
    using writer = wire_writer<Encoder>;

    /** The CBOR code of a failed encoder operation. */
    static boost::system::error_code error_of(basic_result<void, Traits> const& result) {
        return result.error().code;
    }
};

}  // namespace detail

/** Incrementally write one application value as CBOR into caller buffers.

    This is webcpp::wire::basic_serializer over the CBOR encoder: reset(&source,
    options) binds a stable source, read(buffer, ec) fills a caller buffer and
    can split any token across reads, done() reports completion, and the
    throwing read overloads exist when exceptions are enabled. It holds one
    encoder operation at a time and borrows string payload from the source.
    The output equals adapters::write into a span encoder with the same options
    for every buffer size. A failure persists until reset and invalidates every
    byte already produced. Encoder failures keep their CBOR codes; a zero
    capacity read reports errc::output_too_small and a read before any reset
    errc::invalid_state, the binding's codes for the shared conditions.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits = default_traits>
using basic_serializer = wire::basic_serializer<detail::serializer_format<Traits>>;

/** Default-capacity CBOR pull serializer. */
using serializer = basic_serializer<>;

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_SERIALIZER_HPP
