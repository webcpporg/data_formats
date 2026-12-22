// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_SERIALIZER_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_SERIALIZER_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/adapters/binding.hpp>
#include <webcpp/data_formats/message_pack/encoder.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>

#include <webcpp/wire/serializer.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

namespace webcpp::data_formats::message_pack {

namespace adapters::detail {

/** The MessagePack description of the shared Wire pull serializer.

    The encoder writes into the serializer's packet: heads are copied and
    str, bin and ext payloads are borrowed from the source, which must stay
    unchanged until the serializer is done or reset.
    @tparam Text How std::string treats the bytes of a str.
*/
template <text_policy Text>
struct serializer_format {
    /** The binding of the traversal. */
    using binding = output_binding<Text>;
    /** Profile, policies and budgets of the encoder. */
    using options_type = encode_options;
    /** The encoder over the serializer's packet. */
    using pull_encoder = encoder<wire::packet_sink>;

    /** Build the encoder of one root.
        @param packet The serializer's packet.
        @param options Encoder options.
        @return The encoder.
    */
    static pull_encoder make_encoder(wire::packet& packet, options_type options) {
        return pull_encoder(wire::packet_sink{&packet}, options);
    }

    /** The structural writer of the shared traversal.
        @tparam E Encoder type.
    */
    template <class E>
    using writer = wire_writer<E, Text>;

    /** The code of a failed encoder operation.
        @param r A failed result.
        @return Its code.
    */
    static boost::system::error_code error_of(boost::system::result<void> const& r) {
        return r.error();
    }
};

}  // namespace adapters::detail

/** Incrementally write one application value as MessagePack into caller buffers.

    This is webcpp::wire::basic_serializer over the MessagePack encoder:
    reset(&source, options) binds a stable source without writing it,
    read(buffer, ec) fills a caller buffer and can split any token across
    reads, done() reports completion, and throwing read overloads exist when
    exceptions are enabled. It holds one encoder operation at a time and
    borrows payload from the source, never rendering the whole document. The
    output equals adapters::write into any sink with the same options, for
    every buffer size. A failure persists until reset and invalidates every
    byte produced so far. A zero capacity read reports insufficient_buffer
    and a read before any reset invalid_state. Binding a source with a
    sequence or map of unknown size, or under the utf8 policy a record name
    that is not UTF-8, does not compile.
    @tparam Text How std::string treats the bytes of a str.
*/
template <text_policy Text = text_policy::utf8>
using basic_serializer = wire::basic_serializer<adapters::detail::serializer_format<Text>>;

/** The pull serializer whose std::string values must be UTF-8. */
using serializer = basic_serializer<>;

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_SERIALIZER_HPP
