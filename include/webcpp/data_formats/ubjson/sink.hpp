// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_SINK_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_SINK_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/wire/sink.hpp>

namespace webcpp::data_formats::ubjson {

/** A synchronous destination that accepts a whole span or reports an error.

    The encoder writes through any Wire byte sink, and lends stable payload
    to a sink that also provides `write_borrowed`. A failed write commits
    none of the span.
    @tparam S Sink type.
*/
template <class S>
concept byte_sink = wire::byte_sink<S>;

/** Fill caller-owned storage; insufficient_buffer (webcpp.wire) when full. */
using wire::span_sink;

/** Count bytes without storing them, to size an output exactly. */
using wire::count_sink;

/** Append to a std::string, std::vector<std::byte> or a compatible container. */
using wire::append_sink;

/** Forward to a Wire packet, borrowing payload, for the pull serializer. */
using wire::packet_sink;

}  // namespace webcpp::data_formats::ubjson

#endif  // WEBCPP_DATA_FORMATS_UBJSON_SINK_HPP
