// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_HPP

// The shared Wire mapping of UBJSON: the binding and structural writer,
// incremental typed parsing (parser_for), view projection, the
// generic event handler of the push parser, the event writer for
// wire::forward, and the pull serializer. The Codecs
// integration is webcpp/data_formats/ubjson/codecs.hpp, with the
// /webcpp/data_formats//ubjson_codecs target.

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/adapters/binding.hpp>
#include <webcpp/data_formats/ubjson/adapters/event_writer.hpp>
#include <webcpp/data_formats/ubjson/adapters/handler.hpp>
#include <webcpp/data_formats/ubjson/adapters/parser_for.hpp>
#include <webcpp/data_formats/ubjson/adapters/project.hpp>
#include <webcpp/data_formats/ubjson/serializer.hpp>

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_HPP
