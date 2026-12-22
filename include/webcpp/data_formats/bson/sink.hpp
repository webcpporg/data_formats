// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_SINK_HPP
#define WEBCPP_DATA_FORMATS_BSON_SINK_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/wire/sink.hpp>

namespace webcpp::data_formats::bson {

/** A destination the push encoder can write: one that also overwrites
    accepted bytes, because every BSON length precedes its content and is
    known only when the content ends.

    wire::span_sink (caller storage), wire::append_sink (a growable
    container) and wire::count_sink (sizing only) qualify. A forward-only
    sink, such as wire::packet_sink, is refused at compile time; streaming
    output goes through the pull serializer, which sizes the document first.
    @tparam S Sink type.
*/
template <class S>
concept encoder_sink = wire::seekable_sink<S>;

/** Fill caller-owned storage; reports wire::errc::insufficient_buffer when full. */
using wire::span_sink;

/** Append to a std::string, std::vector<std::byte> or a compatible container. */
using wire::append_sink;

/** Count bytes without storing them. */
using wire::count_sink;

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_SINK_HPP
