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

#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/project.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

// readability-trailing-comma takes the comma after an empty {} argument for a
// trailing comma of that list.
// NOLINTBEGIN(readability-trailing-comma)
namespace webcpp::data_formats::ubjson::adapters::detail {

/** Read exactly one root into the destination supplied by Codecs. */
template <adapters::destination T>
void read_complete(T& out, byte_view input, boost::system::error_code& ec,
                   parse_options const& options = {}, wire::project_options projection = {}) {
    // A final input never produces partial text, so no event needs buffering.
    // Keep all grammar, byte budgets and counted ends in the same machine.
    using ubjson::detail::machine;
    machine decoder(options.limits);
    wire::typed_reader<T, input_binding, true> reader(out, projection);
    ec.clear();
    while (!decoder.done() && !reader.done()) {
        auto const n = reader.accepts_bytes() ? decoder.take_bytes(input.size()) : 0;
        if (n != 0) {
            auto block = wire::make_bytes(input.first(n));
            block.where = wire::position::element;
            block.offset = decoder.offset() - n;
            block.depth = static_cast<std::uint32_t>(decoder.depth());
            reader(block, ec);
            input = input.subspan(n);
        } else {
            auto const step = decoder.next(input, true);
            if (step.result != machine::status::event) {
                ec = decoder.failed() ? decoder.error() : make_error_code(errc::incomplete);
                return;
            }
            input = input.subspan(step.consumed);
            auto const& e = decoder.current();
            if (e.kind == event_kind::noop) {
                continue;
            }
            reader(e.to_wire(), ec);
        }
        if (ec) {
            return;
        }
    }
    if (ubjson::detail::leading_noops(input) != input.size()) {
        ec = make_error_code(errc::trailing_data);
    } else if (!decoder.done() || !reader.done()) {
        ec = make_error_code(errc::incomplete);
    }
}

}  // namespace webcpp::data_formats::ubjson::adapters::detail

// NOLINTEND(readability-trailing-comma)

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PARSER_FOR_HPP
