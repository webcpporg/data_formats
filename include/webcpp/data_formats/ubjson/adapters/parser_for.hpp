// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PARSER_FOR_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PARSER_FOR_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/adapters/binding.hpp>
#include <webcpp/data_formats/ubjson/adapters/handler.hpp>
#include <webcpp/data_formats/ubjson/detail/machine.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/options.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <webcpp/wire/project.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <string_view>

// readability-trailing-comma takes the comma after an empty {} argument for a
// trailing comma of that list.
// NOLINTBEGIN(readability-trailing-comma)
namespace webcpp::data_formats::ubjson::adapters::detail {

/** Read exactly one root into the destination supplied by Codecs. */
template <adapters::destination T>
void read_complete(T& out, byte_view input, boost::system::error_code& ec,
                   parse_options const& options = {}, wire::project_options projection = {}) {
    basic_parser<adapters::wire_handler<typed_visitor<T, true>>> p(options, &out, projection);
    auto const n = p.write_some(false, input, ec);
    if (ec) {
        return;
    }
    auto const rest = input.subspan(n);
    if (ubjson::detail::leading_noops(rest) != rest.size()) {
        ec = make_error_code(errc::trailing_data);
        return;
    }
    auto const& reader = p.handler().visitor();
    if (!p.done() || !reader.done()) {
        ec = make_error_code(errc::incomplete);
    }
}

}  // namespace webcpp::data_formats::ubjson::adapters::detail

// NOLINTEND(readability-trailing-comma)

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PARSER_FOR_HPP
