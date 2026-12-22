// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ADAPTERS_EVENT_WRITER_HPP
#define WEBCPP_DATA_FORMATS_CSV_ADAPTERS_EVENT_WRITER_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/encoder.hpp>
#include <webcpp/data_formats/csv/error.hpp>

#include <webcpp/wire/bridge.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::csv::adapters {

/** Write generic events into a CSV encoder, for wire::forward.

    It declares only what a table represents exactly: `begin_array` and
    `end_array` for the table and for each row, and complete `text` for a
    field inside a row. wire::forward therefore refuses, with the shared
    unsupported_value and without writing, every other kind (null, numbers,
    booleans, bytes, maps, tags, extensions, native values) and every
    partial fragment: a number in a field would come back as text, so
    forwarding it would lose its kind. A third array level, or text outside
    a row, is unsupported_shape. The encoder checks the rest: field counts,
    text, header names and budgets.

    Forwarding the events of a wire_cursor reproduces its input byte for
    byte when the input is what the encoder writes with the same options:
    minimal quotes, the selected line break after every record.
    @tparam Encoder A csv::encoder.
*/
template <class Encoder>
struct event_writer {
    /** The result of each operation. */
    using result_type = boost::system::result<void>;

    /** The borrowed encoder. */
    Encoder& out;
    /** Open arrays: 1 inside the table, 2 inside a row. */
    std::uint32_t depth{};

    /** Open the table, or a row inside it.
        @param count Ignored: a table and a row need no declared count.
        @return Success, unsupported_shape for a third level, or the encoder's failure.
    */
    result_type begin_array(std::optional<std::uint64_t> count) {
        static_cast<void>(count);
        if (depth > 1) {
            return make_error_code(errc::unsupported_shape);
        }
        auto r = depth == 0 ? out.begin_table() : out.begin_row();
        if (r) {
            ++depth;
        }
        return r;
    }

    /** Close the current row or the table.
        @return Success, invalid_state outside the table, or the encoder's failure.
    */
    result_type end_array() {
        if (depth == 0) {
            return make_error_code(errc::invalid_state);
        }
        auto r = depth == 2 ? out.end_row() : out.end_table();
        if (r) {
            --depth;
        }
        return r;
    }

    /** Write one complete field.

        The producer may reuse the event buffer as soon as this call returns,
        even when a packet sink delays delivery.
        @param value Unescaped text valid for this call.
        @return Success, unsupported_shape outside a row, or the encoder's failure.
    */
    result_type text(std::string_view value) {
        if (depth != 2) {
            return make_error_code(errc::unsupported_shape);
        }
        return out.finish_field(value, false);
    }

    /** The error code of a failed result.
        @param r A failed result of this writer.
        @return Its code.
    */
    [[nodiscard]] boost::system::error_code error_of(result_type const& r) const {
        return r.error();
    }
};

}  // namespace webcpp::data_formats::csv::adapters

#endif  // WEBCPP_DATA_FORMATS_CSV_ADAPTERS_EVENT_WRITER_HPP
