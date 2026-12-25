// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ADAPTERS_WRITER_HPP
#define WEBCPP_DATA_FORMATS_CSV_ADAPTERS_WRITER_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/adapters/binding.hpp>
#include <webcpp/data_formats/csv/adapters/options.hpp>
#include <webcpp/data_formats/csv/detail/number.hpp>
#include <webcpp/data_formats/csv/encoder.hpp>
#include <webcpp/data_formats/csv/error.hpp>

#include <webcpp/wire/names.hpp>
#include <webcpp/wire/output.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::csv::adapters::detail {

/** A CSV encoder with the table layout of one source, the state of the structural writer.

    `prepare<T>()` binds the compile-time layout of a source type: its shape
    and the resolved column names of its record type, which a header row
    needs before the first value. The number buffer is scratch storage for
    one conversion. It never escapes to a borrowing sink.
    @tparam Encoder A csv::encoder, or an lvalue reference to one.
*/
template <class Encoder>
class table_encoder {
public:
    /** The encoder. */
    Encoder out;
    /** The texts of bool leaves. */
    bool_text booleans{};
    /** The resolved column names of the record type, in declaration order. */
    std::span<std::string_view const> columns;
    /** The shape of the bound source. */
    shape kind{};
    /** Open containers: 1 inside the table, 2 inside a row. */
    std::uint32_t depth{};
    /** Text of the last number. */
    csv::detail::number_text number{};
    /** Whether a layout is bound. */
    bool prepared{};

    /** Build over an encoder.
        @param encoder The encoder or a reference to it.
        @param spellings The texts of bool leaves.
    */
    table_encoder(Encoder encoder, bool_text spellings)
        : out(static_cast<Encoder&&>(encoder)), booleans(spellings) {}

    /** Whether the table is complete.
        @return The encoder's done().
    */
    [[nodiscard]] bool done() const noexcept { return out.done(); }

    /** Bind the layout of a source type.
        @tparam T Table source.
    */
    template <table_source T>
    void prepare() noexcept {
        kind = shape_of<T>;
        // A sequence can be empty. Its header must be known before its first row.
        if constexpr (shape_of<T> == shape::records) {
            columns = wire::record_schema<typename record_type<T>::type, wire_binding>::declared;
        } else {
            columns = {};
        }
        depth = 0;
        prepared = true;
    }
};

/** Present a table encoder as a Wire structural writer.

    The table opens at the root: a root sequence is the table and its
    elements are rows; a root record is a table of one data record. With a
    header the column names are written before the first data record, so
    an empty sequence still has its header. A record's field keys write
    nothing: the header named the columns in declaration order, and the
    values follow that order. A leaf is one field, converted to text with
    the grammars of the readers.
    @tparam E A table_encoder.
*/
template <class E>
struct wire_writer {
    /** The result of every operation. */
    using result_type = boost::system::result<void>;

    /** The borrowed table encoder. */
    E& e;
    /** A leaf can fail conversion before reaching the encoder. */
    errc conversion{};

    /** Open a record: a one-record table at the root, otherwise a row.
        @param count Number of members.
        @param keys Resolved record names in declaration order.
        @return Success or the first failure.
    */
    result_type begin_record(std::size_t count, std::span<std::string_view const> keys) {
        if (count != keys.size()) {
            return make_error_code(errc::invalid_state);
        }
        if (e.depth == 0) {
            e.columns = keys;
            if (auto r = open_table(); !r) {
                return r;
            }
        }
        auto r = e.out.begin_row();
        if (r) {
            ++e.depth;
        }
        return r;
    }

    /** A record key writes nothing.
        @param key Resolved member name, unused: the header named the column.
        @return Success.
    */
    result_type field(std::string_view key) {
        static_cast<void>(key);
        return {};
    }

    /** Close a record: its row, and the table at the root.
        @return Success or the first failure.
    */
    result_type end_record() {
        auto r = e.out.end_row();
        if (!r) {
            return r;
        }
        e.depth = 1;
        if (e.kind == shape::record) {
            e.depth = 0;
            return e.out.end_table();
        }
        return r;
    }

    /** Open a sequence: the table at the root, otherwise a row.
        @param size Element count when known, unused.
        @return Success or the first failure.
    */
    result_type begin_sequence(std::optional<std::size_t> size) {
        static_cast<void>(size);
        if (e.depth == 0) {
            return open_table();
        }
        auto r = e.out.begin_row();
        if (r) {
            e.depth = 2;
        }
        return r;
    }

    /** Close a sequence: a row, or the table at the root.
        @return Success or the first failure.
    */
    result_type end_sequence() {
        auto r = e.depth == 2 ? e.out.end_row() : e.out.end_table();
        if (r) {
            e.depth = e.depth == 2 ? 1 : 0;
        }
        return r;
    }

    /** Write one leaf as one field.
        @tparam T Leaf type.
        @param value Leaf; a string is borrowed until the sink delivered it.
        @return Success or the first failure.
    */
    template <class T>
    result_type leaf(T const& value) {
        std::string_view text;
        if (auto const c = write_text(value, e.booleans, e.number, text); c != errc::success) {
            conversion = c;
            return make_error_code(c);
        }
        // Only a source string remains stable after this operation. The number
        // buffer is reused and bool spellings can belong to temporary options.
        return e.out.finish_field(text, std::is_same_v<T, std::string>);
    }

    /** Columns follow the declaration order of the record.
        @return key_order::declaration.
    */
    static constexpr wire::key_order record_order() noexcept {
        return wire::key_order::declaration;
    }

private:
    result_type open_table() {
        if (!e.prepared) {
            return make_error_code(errc::invalid_state);
        }
        if (auto r = e.out.begin_table(); !r) {
            return r;
        }
        if (e.kind == shape::rows || e.out.options().dialect.header != header_row::present) {
            e.depth = 1;
            return {};
        }
        if (auto r = e.out.begin_row(); !r) {
            return r;
        }
        auto room = e.out.options().limits.max_header_bytes;
        for (auto const name : e.columns) {
            if (auto r = e.out.write_field(name, true, &room); !r) {
                return r;
            }
        }
        auto r = e.out.end_row();
        if (r) {
            e.depth = 1;
        }
        return r;
    }
};

/** Write one complete table through a table encoder.
    @tparam E A table_encoder.
    @tparam T Table source.
    @param e Table encoder before its table.
    @param source Value kept alive and unchanged during the call.
    @return Success or the first failure.
*/
template <class E, table_source T>
boost::system::result<void> write_table(E& e, T const& source) {
    if (auto const b = csv::detail::validate(e.booleans); b != errc::success) {
        return make_error_code(b);
    }
    e.template prepare<T>();
    wire_writer<E> w{e};
    if (wire::write_direct<wire_binding>(source, w)) {
        return {};
    }
    if (w.conversion != errc::success) {
        return make_error_code(w.conversion);
    }
    auto const ec = e.out.error();
    return ec ? ec : make_error_code(errc::invalid_state);
}

}  // namespace webcpp::data_formats::csv::adapters::detail

namespace webcpp::data_formats::csv::adapters {

/** Write one value as a complete table through an idle encoder.

    The encoder's options decide the dialect: with a header the resolved
    member names come first, in declaration order. Wire checks their uniqueness
    at compile time. The complete write uses webcpp::wire::write_direct.
    Only source strings and schema names are lent to a borrowing sink. Keep
    the source alive and unchanged until the sink delivered them.
    @tparam Sink The encoder's sink.
    @tparam T Table source.
    @param out Encoder before begin_table.
    @param source Value kept alive and unchanged.
    @param booleans The texts of bool leaves.
    @return Success or the first failure; an encoder failure also stays in the encoder.
*/
template <class Sink, table_source T>
boost::system::result<void> write(encoder<Sink>& out, T const& source, bool_text booleans = {}) {
    detail::table_encoder<encoder<Sink>&> e(out, booleans);
    return detail::write_table(e, source);
}

}  // namespace webcpp::data_formats::csv::adapters

#endif  // WEBCPP_DATA_FORMATS_CSV_ADAPTERS_WRITER_HPP
