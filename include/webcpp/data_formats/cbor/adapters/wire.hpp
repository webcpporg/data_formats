// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_HPP

// The shared Wire mapping of CBOR (target /webcpp/data_formats//cbor_wire): the binding and
// push writer, the projection of lazy views, the generic event mapping for push
// parsing and pull cursors, the event writer for wire::forward and the pull
// serializer. The Codecs integration is webcpp/data_formats/cbor/adapters/wire/codecs.hpp,
// which also needs the /webcpp/data_formats//cbor_codecs target.

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/cursor.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/event_writer.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/events.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/handler.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/project.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/serializer.hpp>

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_HPP
