// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_SERIALIZER_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_SERIALIZER_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/adapters/binding.hpp>
#include <webcpp/data_formats/ubjson/encoder.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/sink.hpp>

#include <webcpp/wire/serializer.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <array>
#include <memory>
#include <string>

namespace webcpp::data_formats::ubjson {

namespace adapters::detail {

/** The UBJSON description of the shared Wire pull serializer. */
struct serializer_format {
    /** The UBJSON output binding. */
    using binding = wire_binding;
    /** Output budgets and the non-finite policy. */
    using options_type = encode_options;
    /** The UBJSON encoder over the serializer's packet, lending payload. */
    using pull_encoder = encoder<wire::packet_sink>;

    /** Build the encoder of one root.
        @param packet The serializer's packet.
        @param options Output options.
        @return An encoder writing into the packet.
    */
    static pull_encoder make_encoder(wire::packet& packet, options_type options) {
        return pull_encoder(wire::packet_sink{&packet}, options);
    }

    /** The structural writer of the shared traversal. */
    template <class Encoder>
    using writer = wire_writer<Encoder>;

    /** The UBJSON code of a failed encoder operation.
        @param result A failed result.
        @return Its code.
    */
    static boost::system::error_code error_of(pull_encoder::result_type const& result) {
        return result.error();
    }
};

}  // namespace adapters::detail

/** Incrementally write one application value as UBJSON into caller buffers.

    This is webcpp::wire::basic_serializer over the UBJSON encoder:
    reset(&source, options) binds a stable source without writing,
    read(buffer, ec) fills a caller buffer and can split any token across
    reads, done() reports completion, and the throwing read overloads exist
    when exceptions are enabled. It holds one encoder operation at a time and
    borrows string, key and binary payload from the source, which must stay
    alive and unchanged until done() or reset. The output equals Codecs encoding
    for every buffer size. A failure persists until reset and invalidates
    every byte already produced. Encoder failures keep their UBJSON codes; a
    read before any reset is errc::invalid_state and a zero-capacity read
    while output is pending is wire::errc::insufficient_buffer.
*/
using serializer = wire::basic_serializer<adapters::detail::serializer_format>;

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_SERIALIZER_HPP
