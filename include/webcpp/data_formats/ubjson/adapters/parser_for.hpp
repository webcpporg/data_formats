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
#include <boost/config.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

// readability-trailing-comma takes the comma after an empty {} argument for a
// trailing comma of that list.
// NOLINTBEGIN(readability-trailing-comma)
namespace webcpp::data_formats::ubjson::adapters::detail {

/** Borrow each event until the reader asks for the next one. */
struct typed_source {
    /** The same recognizer used for streaming input. */
    ubjson::detail::machine decoder;

    /** Project one event, including a byte run when the destination permits it. */
    BOOST_FORCEINLINE wire::event operator()(bool accepts_bytes, boost::system::error_code& error) {
        if (accepts_bytes) {
            auto const data = decoder.take_bytes();
            if (!data.empty()) {
                auto block = wire::make_bytes(data);
                block.where = wire::position::element;
                block.offset = decoder.offset() - data.size();
                block.depth = static_cast<std::uint32_t>(decoder.depth());
                return block;
            }
        }
        for (;;) {
            if (decoder.next() != ubjson::detail::machine::status::event) {
                error = decoder.failed() ? decoder.error() : make_error_code(errc::incomplete);
                return {};
            }
            auto const& e = decoder.current();
            if (e.kind != event_kind::noop) {
                return e.to_wire();
            }
        }
    }
};

/** Read exactly one root into the destination supplied by Codecs. */
template <adapters::destination T>
void read_complete(T& out, byte_view input, boost::system::error_code& ec,
                   parse_options const& options = {}, wire::project_options projection = {}) {
    // A final input never produces partial text, so no event needs buffering.
    // Keep all grammar, byte budgets and counted ends in the same machine.
    using ubjson::detail::machine;
    typed_source next{machine(input, options.limits)};
    wire::read_value<input_binding>(out, next, ec, projection);
    if (ec) {
        return;
    }
    input = input.subspan(next.decoder.offset());
    if (ubjson::detail::leading_noops(input) != input.size()) {
        ec = make_error_code(errc::trailing_data);
    } else if (!next.decoder.done()) {
        ec = make_error_code(errc::incomplete);
    }
}

}  // namespace webcpp::data_formats::ubjson::adapters::detail

// NOLINTEND(readability-trailing-comma)

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PARSER_FOR_HPP
