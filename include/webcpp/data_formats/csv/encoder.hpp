// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_ENCODER_HPP
#define WEBCPP_DATA_FORMATS_CSV_ENCODER_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/detail/header_names.hpp>
#include <webcpp/data_formats/csv/detail/text.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/options.hpp>
#include <webcpp/data_formats/csv/sink.hpp>

#include <webcpp/wire/bytes.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory_resource>
#include <string_view>
#include <type_traits>

namespace webcpp::data_formats::csv {

namespace adapters {

template <class Encoder>
struct event_writer;

namespace detail {
template <class E>
struct wire_writer;
}  // namespace detail

}  // namespace adapters

/** Write one table through a sink, refusing every call the dialect cannot read back.

    The call sequence is `begin_table()`, then per record `begin_row()`, one
    `field(value)` per field (or `field_part` pieces closed by `field`), and
    `end_row()`, then `end_table()`. The encoder quotes exactly when needed:
    when the value holds the delimiter, the quote, CR or LF; for a record of
    one empty field; for a first field starting with U+FEFF; for an empty
    last field the dialect would reject; and on request for padded values or
    for every field. It doubles every quote inside quotes, writes the
    selected line break after every record, never trims, never rewrites a
    value (a leading `=` stays as it is) and never infers a type.

    It refuses, without writing anything for the call: a field outside a
    record, a record without fields, a field count different from the first
    record's (unless ragged rows are allowed), repeated header names (unless
    allowed), text the dialect does not accept, a second table, and output
    beyond `limits`. The first failure is kept until reset(); output written
    before it stays in the sink and should be discarded. A field written in
    pieces is always quoted, because its content is unknown in advance.

    The encoder holds its sink the way Wire sinks are meant to be held: an
    lvalue sink is referenced (the caller keeps it alive and inspects it),
    and a handle such as wire::packet_sink or an append_sink passed as an
    rvalue is copied in, so that the encoder moves and returns by value.
    Class template argument deduction selects a reference for an lvalue and a
    value for an rvalue.
    @tparam Sink A byte_sink, or an lvalue reference to one; field text goes
    through write_borrowed when the sink has it.
*/
template <class Sink>
    requires byte_sink<std::remove_reference_t<Sink>>
// Assigning header storage may allocate with unequal PMR resources.
class encoder {  // NOLINT(bugprone-exception-escape)
    template <class Encoder>
    friend struct adapters::event_writer;
    template <class E>
    friend struct adapters::detail::wire_writer;

    using code = boost::system::error_code;
    using result_type = boost::system::result<void>;
    using sink_type = std::remove_reference_t<Sink>;

    enum class phase : std::uint8_t { idle, table, row, part, done };

    Sink sink_;
    encode_options options_;
    detail::header_names header_;
    code error_;
    phase phase_ = phase::idle;
    std::uint64_t rows_{};
    std::uint64_t fields_{};
    std::uint64_t expected_{};
    std::uint64_t written_{};
    std::uint64_t record_bytes_{};
    std::uint64_t part_bytes_{};
    detail::utf8_state utf8_{};
    bool last_empty_{};

    result_type refuse(errc e) {
        error_ = make_error_code(e);
        return error_;
    }

    [[nodiscard]] bool header_row() const noexcept {
        return rows_ == 0 && options_.dialect.header == header_row::present;
    }

    [[nodiscard]] std::uint64_t quotes_in(std::string_view s) const noexcept {
        return static_cast<std::uint64_t>(std::ranges::count(s, options_.dialect.quote));
    }

    [[nodiscard]] bool needs_quotes(std::string_view v) const noexcept {
        auto const& d = options_.dialect;
        if (options_.quoting == quoting::all) {
            return true;
        }
        for (char const c : v) {
            if (c == d.delimiter || c == d.quote || c == '\r' || c == '\n') {
                return true;
            }
        }
        if (rows_ == 0 && fields_ == 0 && v.starts_with("\xEF\xBB\xBF")) {
            return true;
        }
        if (options_.quote_padded && !v.empty()) {
            auto const is_pad = [](char c) { return c == ' ' || c == '\t'; };
            if (is_pad(v.front()) || is_pad(v.back())) {
                return true;
            }
        }
        return false;
    }

    // Check the budgets of `cost` more bytes in the record and the output.
    [[nodiscard]] errc budget(std::uint64_t cost) const noexcept {
        auto const& l = options_.limits;
        if (cost > l.max_record_bytes || record_bytes_ > l.max_record_bytes - cost) {
            return errc::record_limit_exceeded;
        }
        if (cost > l.max_input_bytes || written_ > l.max_input_bytes - cost) {
            return errc::output_limit_exceeded;
        }
        return errc::success;
    }

    // Checks every field shares before its first byte.
    [[nodiscard]] errc admit_field() const noexcept {
        if (fields_ >= options_.limits.max_fields) {
            return errc::too_many_fields;
        }
        if (options_.dialect.ragged == ragged_rows::reject && rows_ > 0 && fields_ >= expected_) {
            return errc::field_count_mismatch;
        }
        return errc::success;
    }

    // Only a direct field call promises stable input until delivery.
    bool put(std::string_view s, bool borrow = false) {
        if (s.empty()) {
            return true;
        }
        code ec;
        if constexpr (wire::borrowing_sink<sink_type>) {
            if (borrow) {
                sink_.write_borrowed(wire::as_bytes(s), ec);
            } else {
                sink_.write(wire::as_bytes(s), ec);
            }
        } else {
            sink_.write(wire::as_bytes(s), ec);
        }
        if (ec) {
            error_ = ec;
            return false;
        }
        written_ += s.size();
        record_bytes_ += s.size();
        return true;
    }

    // Preserve the input lifetime policy for each segment. Copy the extra quote.
    bool escaped(std::string_view v, bool borrow) {
        auto const q = options_.dialect.quote;
        while (!v.empty()) {
            auto const cut = v.find(q);
            if (cut == std::string_view::npos) {
                return put(v, borrow);
            }
            if (!put(v.substr(0, cut + 1), borrow) || !put(std::string_view(&q, 1))) {
                return false;
            }
            v.remove_prefix(cut + 1);
        }
        return true;
    }

    errc keep_name(std::string_view piece, bool complete) {
        if (!header_row()) {
            return errc::success;
        }
        if (auto const e = header_.append(piece, options_.limits.max_header_bytes);
            e != errc::success) {
            return e;
        }
        return complete ? header_.finish(written_) : errc::success;
    }

    result_type write_field(std::string_view value, bool borrow,
                            std::uint64_t* schema_room = nullptr) {
        if (auto const e = admit_field(); e != errc::success) {
            return refuse(e);
        }
        detail::utf8_state u{};
        if (auto const t = detail::check_text(value, options_.dialect, u);
            t.code != errc::success) {
            return refuse(t.code);
        }
        if (u.need != 0u) {
            return refuse(errc::invalid_utf8);
        }
        bool const quoted = needs_quotes(value);
        auto const raw = quoted ? value.size() + quotes_in(value) + 2 : value.size();
        if (raw > options_.limits.max_field_bytes) {
            return refuse(errc::field_limit_exceeded);
        }
        if (auto const e = budget(raw + (fields_ > 0 ? 1 : 0)); e != errc::success) {
            return refuse(e);
        }
        // Wire has already proved the schema names unique. Charge each unescaped
        // name at the usual point, without retaining it for another comparison.
        if (schema_room != nullptr) {
            if (value.size() > *schema_room) {
                return refuse(errc::header_limit_exceeded);
            }
            *schema_room -= value.size();
        } else if (auto const e = keep_name(value, true); e != errc::success) {
            return refuse(e);
        }
        auto const q = std::string_view(&options_.dialect.quote, 1);
        if (fields_ > 0 && !put(std::string_view(&options_.dialect.delimiter, 1))) {
            return error_;
        }
        if (quoted) {
            if (!put(q) || !escaped(value, borrow) || !put(q)) {
                return error_;
            }
        } else if (!put(value, borrow)) {
            return error_;
        }
        last_empty_ = !quoted && value.empty();
        ++fields_;
        return {};
    }

public:
    /** Bind a sink.
        @param sink A sink handle, or a reference to a sink kept alive while the encoder writes.
        @param options Dialect, budgets and writing style; invalid options fail every call.
        @param resource Resource for the header names, kept alive by the caller.
    */
    explicit encoder(Sink sink, encode_options const& options = encode_options(),
                     std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : sink_(static_cast<Sink&&>(sink)), options_(options), header_(resource) {
        if (auto const e = validate(options_); e != errc::success) {
            error_ = make_error_code(e);
        }
    }

    /** The sink.
        @return The held handle, or the referenced sink.
    */
    [[nodiscard]] sink_type& sink() noexcept { return sink_; }

    /** The sink.
        @return The held handle, or the referenced sink.
    */
    [[nodiscard]] sink_type const& sink() const noexcept { return sink_; }

    /** The options in effect.
        @return The options given at construction.
    */
    [[nodiscard]] encode_options const& options() const noexcept { return options_; }

    /** Whether the table is complete.
        @return True after a successful end_table(), until reset().
    */
    [[nodiscard]] bool done() const noexcept { return phase_ == phase::done; }

    /** The first failure.
        @return The sticky error, or success.
    */
    [[nodiscard]] code error() const noexcept { return error_; }

    /** Bytes accepted by the sink.
        @return The count since construction or reset.
    */
    [[nodiscard]] std::uint64_t bytes_written() const noexcept { return written_; }

    /** Records written completely.
        @return The count, the header included.
    */
    [[nodiscard]] std::uint64_t rows() const noexcept { return rows_; }

    /** Forget the table and any failure, keeping the sink, the options and capacity. */
    void reset() noexcept {
        header_.clear();
        error_.clear();
        if (auto const e = validate(options_); e != errc::success) {
            error_ = make_error_code(e);
        }
        phase_ = phase::idle;
        rows_ = fields_ = expected_ = written_ = record_bytes_ = part_bytes_ = 0;
        utf8_ = {};
        last_empty_ = false;
    }

    /** Start the table without writing bytes.
        @return Success, invalid_state for a second table, or the stored failure.
    */
    result_type begin_table() {
        if (error_) {
            return error_;
        }
        if (phase_ != phase::idle) {
            return refuse(errc::invalid_state);
        }
        phase_ = phase::table;
        return {};
    }

    /** Start a record without writing bytes.
        @return Success, invalid_state outside a table or inside a record,
        too_many_records, or the stored failure.
    */
    result_type begin_row() {
        if (error_) {
            return error_;
        }
        if (phase_ != phase::table) {
            return refuse(errc::invalid_state);
        }
        if (rows_ >= options_.limits.max_records) {
            return refuse(errc::too_many_records);
        }
        phase_ = phase::row;
        fields_ = 0;
        record_bytes_ = 0;
        last_empty_ = false;
        return {};
    }

    /** Write one complete field, or close a field written in pieces.
        @param value Unescaped text, borrowed until the sink delivered it.
        @return Success or the first failure.
    */
    result_type field(std::string_view value) { return finish_field(value, true); }

private:
    result_type finish_field(std::string_view value, bool borrow) {
        if (error_) {
            return error_;
        }
        if (phase_ == phase::row) {
            return write_field(value, borrow);
        }
        if (phase_ != phase::part) {
            return refuse(errc::invalid_state);
        }
        if (auto const t = detail::check_text(value, options_.dialect, utf8_);
            t.code != errc::success) {
            return refuse(t.code);
        }
        if (utf8_.need != 0u) {
            return refuse(errc::invalid_utf8);
        }
        auto const raw = value.size() + quotes_in(value) + 1;
        if (raw > options_.limits.max_field_bytes ||
            part_bytes_ > options_.limits.max_field_bytes - raw) {
            return refuse(errc::field_limit_exceeded);
        }
        if (auto const e = budget(raw); e != errc::success) {
            return refuse(e);
        }
        if (auto const e = keep_name(value, true); e != errc::success) {
            return refuse(e);
        }
        auto const q = std::string_view(&options_.dialect.quote, 1);
        if (!escaped(value, borrow) || !put(q)) {
            return error_;
        }
        last_empty_ = false;
        ++fields_;
        phase_ = phase::row;
        return {};
    }

public:
    /** Write a piece of a field whose remaining text follows; the field is quoted.
        @param piece Unescaped text, borrowed until the sink delivered it.
        @return Success or the first failure.
    */
    result_type field_part(std::string_view piece) {
        if (error_) {
            return error_;
        }
        if (phase_ != phase::row && phase_ != phase::part) {
            return refuse(errc::invalid_state);
        }
        bool const first = phase_ == phase::row;
        if (first) {
            if (auto const e = admit_field(); e != errc::success) {
                return refuse(e);
            }
            utf8_ = {};
            part_bytes_ = 0;
        }
        auto state = utf8_;
        if (auto const t = detail::check_text(piece, options_.dialect, state);
            t.code != errc::success) {
            return refuse(t.code);
        }
        // The opening quote, and the delimiter before every field but the first.
        std::uint64_t opening = 0;
        if (first) {
            opening = fields_ > 0 ? 2 : 1;
        }
        auto const raw = piece.size() + quotes_in(piece);
        // The field keeps room for its closing quote.
        auto const before = first ? std::uint64_t{1} : part_bytes_;
        auto const& max = options_.limits.max_field_bytes;
        if (raw + 1 > max || before > max - raw - 1) {
            return refuse(errc::field_limit_exceeded);
        }
        if (auto const e = budget(raw + opening); e != errc::success) {
            return refuse(e);
        }
        if (auto const e = keep_name(piece, false); e != errc::success) {
            return refuse(e);
        }
        utf8_ = state;
        auto const q = std::string_view(&options_.dialect.quote, 1);
        if (first) {
            if (fields_ > 0 && !put(std::string_view(&options_.dialect.delimiter, 1))) {
                return error_;
            }
            if (!put(q)) {
                return error_;
            }
            part_bytes_ = 1;
            phase_ = phase::part;
        }
        if (!escaped(piece, true)) {
            return error_;
        }
        part_bytes_ += raw;
        return {};
    }

    /** Write several complete fields.
        @param values Unescaped texts.
        @return Success or the first failure.
    */
    result_type fields(std::initializer_list<std::string_view> values) {
        for (auto const v : values) {
            if (auto r = field(v); !r) {
                return r;
            }
        }
        return {};
    }

    /** End a record with the selected line break.
        @return Success, empty_row, field_count_mismatch, duplicate_header,
        invalid_state, a budget error or the stored failure.
    */
    result_type end_row() {
        if (error_) {
            return error_;
        }
        if (phase_ != phase::row) {
            return refuse(errc::invalid_state);
        }
        if (fields_ == 0) {
            return refuse(errc::empty_row);
        }
        auto const& d = options_.dialect;
        if (d.ragged == ragged_rows::reject && rows_ > 0 && fields_ != expected_) {
            return refuse(errc::field_count_mismatch);
        }
        if (header_row() && d.duplicates == duplicate_headers::reject && header_.size() != 0) {
            errc e{};
            if (header_.duplicate(e)) {
                return refuse(errc::duplicate_header);
            }
            if (e != errc::success) {
                return refuse(e);
            }
        }
        // An empty last field writes nothing; it needs quotes when it is the only
        // field (a blank line) or when the dialect rejects a trailing delimiter.
        bool const close_empty =
            last_empty_ && (fields_ == 1 || d.terminal == terminal_empty::reject);
        std::string_view const eol = options_.terminator == line_break::crlf ? "\r\n" : "\n";
        auto const extra = (close_empty ? 2 : 0) + eol.size();
        if (close_empty && 2 > options_.limits.max_field_bytes) {
            return refuse(errc::field_limit_exceeded);
        }
        if (auto const e = budget(extra); e != errc::success) {
            return refuse(e);
        }
        if (close_empty) {
            std::array<char, 2> const pair{d.quote, d.quote};
            if (!put(std::string_view(pair.data(), pair.size()))) {
                return error_;
            }
        }
        if (!put(eol)) {
            return error_;
        }
        if (rows_ == 0) {
            expected_ = fields_;
        }
        ++rows_;
        phase_ = phase::table;
        return {};
    }

    /** Write a complete record.
        @param values Unescaped texts, one at least.
        @return Success or the first failure.
    */
    result_type row(std::initializer_list<std::string_view> values) {
        if (auto r = begin_row(); !r) {
            return r;
        }
        if (auto r = fields(values); !r) {
            return r;
        }
        return end_row();
    }

    /** End the table without writing bytes.
        @return Success, invalid_state inside a record, missing_header when the
        dialect declares a header and no record was written, empty_table when
        the dialect reads an empty input as one record, or the stored failure.
    */
    result_type end_table() {
        if (error_) {
            return error_;
        }
        if (phase_ != phase::table) {
            return refuse(errc::invalid_state);
        }
        if (rows_ == 0 && options_.dialect.header == header_row::present) {
            return refuse(errc::missing_header);
        }
        if (rows_ == 0 && options_.dialect.empty == empty_input::one_empty_field) {
            return refuse(errc::empty_table);
        }
        phase_ = phase::done;
        return {};
    }
};

/** An lvalue sink is referenced: the caller keeps it alive and inspects it.
    @tparam S Sink type.
*/
template <class S>
encoder(S&) -> encoder<S&>;

/** An lvalue sink is referenced, with options.
    @tparam S Sink type.
*/
template <class S>
encoder(S&, encode_options const&) -> encoder<S&>;

/** An lvalue sink is referenced, with options and a memory resource.
    @tparam S Sink type.
*/
template <class S>
encoder(S&, encode_options const&, std::pmr::memory_resource*) -> encoder<S&>;

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_ENCODER_HPP
