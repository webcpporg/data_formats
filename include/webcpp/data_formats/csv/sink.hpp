// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_SINK_HPP
#define WEBCPP_DATA_FORMATS_CSV_SINK_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/wire/sink.hpp>

#include <string>

namespace webcpp::data_formats::csv {

/** A synchronous destination that accepts a whole span or reports an error.

    It is the Wire byte sink: `write(byte_view, error_code&)`, where a failed
    write commits none of the span. A sink that also offers
    `write_borrowed(byte_view, error_code&)` receives field text by
    reference; the encoder's caller then keeps that text alive until the sink
    delivered it.
    @tparam S Sink type.
*/
template <class S>
concept byte_sink = wire::byte_sink<S>;

/** Fill caller-owned storage; a write that does not fit is insufficient_buffer. */
using wire::span_sink;

/** Count bytes without storing them, to size an output first. */
using wire::count_sink;

/** Append to a growable container of characters or bytes. */
using wire::append_sink;

/** Append to a std::string. */
using string_sink = wire::append_sink<std::string>;

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_SINK_HPP
