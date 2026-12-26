// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_DETAIL_MACHINE_HPP
#define WEBCPP_DATA_FORMATS_CSV_DETAIL_MACHINE_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/detail/header_names.hpp>
#include <webcpp/data_formats/csv/detail/text.hpp>
#include <webcpp/data_formats/csv/diagnostic.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/options.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::csv::detail {

/** What one step of the recognizer produced. */
enum class signal : std::uint8_t {
    /** An event is available through current(). */
    event,
    /** Every byte was consumed without completing an event; supply more input. */
    need_input,
    /** The input is malformed or a budget is exceeded; see failure(). */
    error,
};

/** The outcome of one step. */
struct step {
    /** Bytes consumed from the argument of this step. */
    std::size_t consumed{};
    /** What the step produced. */
    signal what{};
};

/** The single resumable token recognizer of CSV, shared by every reader.

    Each call of next() examines input from the saved state and returns after
    at most one native event, after consuming every byte of a non-final
    chunk, or at the first error. Any fragmentation of the input gives the
    same events up to piece boundaries and the same errors at the same
    offsets. The recognizer carries across chunks only its state, up to two
    byte order mark bytes and the state of an unfinished UTF-8 sequence;
    pieces never span chunks. Every budget of `limits` is checked before a
    byte is admitted, with 64-bit arithmetic on every target.

    The grammar is RFC 4180 with the choices of the dialect. Header names are
    copied into owned storage, bounded by `limits::max_header_bytes`, because
    a reader needs them after their input expired.
*/
class machine {
    enum class state : std::uint8_t {
        start,
        bom,
        table,
        row_start,
        skip_cr,
        field_start,
        unquoted,
        quoted,
        quote_pending,
        row_tail,
        cr_pending,
        finished,
        failed,
    };

    static constexpr std::uint64_t unbounded = std::numeric_limits<std::uint64_t>::max();

    parse_options options_;
    std::array<byte_class, 256> classes_{};
    header_names header_;
    event event_{};
    diagnostic failure_{};
    state state_ = state::start;
    errc invalid_ = errc::success;

    // Absolute offset of the first byte of the current argument.
    std::uint64_t base_{};
    std::uint64_t data_start_{};
    std::uint64_t rows_{};
    std::uint64_t field_{};
    std::uint64_t expected_{};
    std::uint64_t record_begin_{};
    std::uint64_t record_stop_{};
    std::uint64_t field_begin_{};
    std::uint64_t field_stop_{};
    std::uint64_t field_size_{};
    std::uint64_t escapes_{};
    std::uint64_t delimiter_at_{};
    std::uint64_t cr_at_{};
    // A pending piece of the current argument: [piece_begin_, piece_end_).
    std::size_t piece_begin_{};
    std::size_t piece_end_{};
    utf8_state utf8_{};
    std::array<char, 3> held_{};
    std::uint8_t held_count_{};
    std::uint8_t replay_{};
    bool quoted_{};
    bool bom_{};
    bool empty_row_{};

    static constexpr std::uint64_t add(std::uint64_t a, std::uint64_t b) noexcept {
        return b > unbounded - a ? unbounded : a + b;
    }

    [[nodiscard]] bool header_row() const noexcept {
        return rows_ == 0 && options_.dialect.header == header_row::present;
    }

    step emit(std::size_t pos) noexcept {
        base_ += pos;
        return {.consumed = pos, .what = signal::event};
    }

    step starve(std::size_t pos) noexcept {
        base_ += pos;
        return {.consumed = pos, .what = signal::need_input};
    }

    step fail(std::size_t pos, errc code, std::uint64_t at) noexcept {
        failure_ = {
            .code = make_error_code(code),
            .where = {.offset = at, .row = rows_, .field = field_},
        };
        state_ = state::failed;
        base_ += pos;
        return {.consumed = pos, .what = signal::error};
    }

    void start_event(event_kind kind) noexcept {
        event_ = {};
        event_.kind = kind;
        event_.row = rows_;
        event_.header = header_row();
    }

    // Keep a piece of a header name; pieces of other records are not retained.
    // A piece is a contiguous slice of the input, so the first byte past the
    // budget has a position independent of chunking.
    errc keep(std::string_view piece, std::uint64_t& at) noexcept {
        if (!header_row() || piece.empty()) {
            return errc::success;
        }
        auto const room = header_.room(options_.limits.max_header_bytes);
        if (piece.size() > room) {
            at += room;
            return errc::header_limit_exceeded;
        }
        return header_.append(piece, options_.limits.max_header_bytes);
    }

    step part(std::size_t pos, std::string_view piece, std::uint64_t at) noexcept {
        if (auto const e = keep(piece, at); e != errc::success) {
            return fail(pos, e, at);
        }
        field_size_ += piece.size();
        start_event(event_kind::field_part);
        event_.data = piece;
        event_.offset = at;
        event_.field = field_;
        event_.size = field_size_;
        event_.quoted = quoted_;
        return emit(pos);
    }

    step end_field(std::size_t pos, std::string_view piece, std::uint64_t piece_at,
                   std::uint64_t raw_end, state next) noexcept {
        if (auto const e = keep(piece, piece_at); e != errc::success) {
            return fail(pos, e, piece_at);
        }
        if (header_row()) {
            if (auto const e = header_.finish(field_begin_); e != errc::success) {
                return fail(pos, e, field_begin_);
            }
        }
        field_size_ += piece.size();
        start_event(event_kind::field_end);
        event_.data = piece;
        event_.offset = field_begin_;
        event_.end = raw_end;
        event_.field = field_;
        event_.size = field_size_;
        event_.escapes = escapes_;
        event_.quoted = quoted_;
        ++field_;
        state_ = next;
        return emit(pos);
    }

    step begin_row(std::size_t pos, std::uint64_t at) noexcept {
        if (rows_ >= options_.limits.max_records) {
            return fail(pos, errc::too_many_records, at);
        }
        field_ = 0;
        if (options_.limits.max_fields == 0) {
            return fail(pos, errc::too_many_fields, at);
        }
        record_begin_ = at;
        record_stop_ = add(at, options_.limits.max_record_bytes);
        delimiter_at_ = at;
        start_event(event_kind::row_begin);
        event_.offset = at;
        state_ = state::field_start;
        return emit(pos);
    }

    step end_row(std::size_t pos, terminator kind, std::uint64_t end) noexcept {
        auto const at = end - length(kind);
        if (options_.dialect.ragged == ragged_rows::reject && rows_ > 0 && field_ != expected_) {
            return fail(pos, errc::field_count_mismatch, at);
        }
        if (header_row() && options_.dialect.duplicates == duplicate_headers::reject) {
            errc e{};
            auto const twin = header_.duplicate(e);
            if (e != errc::success) {
                return fail(pos, e, at);
            }
            if (twin) {
                failure_ = {
                    .code = make_error_code(errc::duplicate_header),
                    .where = {.offset = header_.offset(*twin), .row = rows_, .field = *twin},
                };
                state_ = state::failed;
                base_ += pos;
                return {.consumed = pos, .what = signal::error};
            }
        }
        if (rows_ == 0) {
            expected_ = field_;
        }
        start_event(event_kind::row_end);
        event_.offset = record_begin_;
        event_.end = end;
        event_.field = field_;
        event_.terminator = kind;
        ++rows_;
        field_ = 0;
        empty_row_ = false;
        state_ = state::row_start;
        return emit(pos);
    }

    // The first absolute offset past the field and record budgets.
    [[nodiscard]] std::uint64_t stop() const noexcept {
        return field_stop_ < record_stop_ ? field_stop_ : record_stop_;
    }

    // The first absolute offset past the header budget, for a pending piece of
    // the current argument starting at piece_begin_. A piece is a contiguous
    // slice of unescaped bytes, so the offset does not depend on chunking.
    [[nodiscard]] std::uint64_t header_stop() const noexcept {
        if (!header_row()) {
            return unbounded;
        }
        return add(base_ + piece_begin_, header_.room(options_.limits.max_header_bytes));
    }

    // The end of a scan of the current argument, before every budget.
    [[nodiscard]] std::size_t scan_end(std::size_t n) const noexcept {
        auto const hard = stop();
        auto const soft = header_stop();
        auto const limit = (hard < soft ? hard : soft) - base_;
        return limit < n ? static_cast<std::size_t>(limit) : n;
    }

    // The budget error for a byte that is not a field end at a scan's end.
    [[nodiscard]] errc budget_error(std::uint64_t at) const noexcept {
        if (at >= record_stop_) {
            return errc::record_limit_exceeded;
        }
        if (at >= field_stop_) {
            return errc::field_limit_exceeded;
        }
        return errc::header_limit_exceeded;
    }

    // Admit one byte of the current record, or of the current field too.
    [[nodiscard]] errc admit(std::uint64_t at, bool in_field) const noexcept {
        if (at >= record_stop_) {
            return errc::record_limit_exceeded;
        }
        if (in_field && at >= field_stop_) {
            return errc::field_limit_exceeded;
        }
        return errc::success;
    }

    void open_field(std::uint64_t at, bool quoted) noexcept {
        field_begin_ = at;
        field_stop_ = add(at, options_.limits.max_field_bytes);
        field_size_ = 0;
        escapes_ = 0;
        quoted_ = quoted;
        utf8_ = {};
    }

    // Scan text bytes of the current field from pos, up to a byte that needs a
    // decision. Returns the class of that byte, or text when pos reached end.
    byte_class scan(char const* p, std::size_t& pos, std::size_t end, bool in_quotes,
                    errc& code) noexcept {
        while (pos < end) {
            auto const b = static_cast<unsigned char>(p[pos]);
            if (utf8_.need != 0u) {
                if (!utf8_.next(b)) {
                    code = errc::invalid_utf8;
                    return byte_class::invalid;
                }
                ++pos;
                continue;
            }
            auto const c = classes_[b];
            switch (c) {
                case byte_class::text:
                    // An ASCII run leaves the UTF-8 state unchanged. Stop at
                    // the first byte requiring a dialect or encoding decision.
                    do {
                        ++pos;
                    } while (pos < end &&
                             classes_[static_cast<unsigned char>(p[pos])] == byte_class::text);
                    continue;
                case byte_class::lead:
                    utf8_.lead(b);
                    ++pos;
                    continue;
                case byte_class::invalid: code = errc::invalid_utf8; return c;
                case byte_class::control: code = errc::control_character; return c;
                case byte_class::delimiter:
                case byte_class::cr:
                case byte_class::lf:
                    if (in_quotes) {
                        ++pos;
                        continue;
                    }
                    return c;
                case byte_class::quote: return c;
            }
        }
        return byte_class::text;
    }

    // The argument of the current step and the reading position in it.
    struct chunk {
        char const* data;
        std::size_t size;
        std::size_t pos;
        bool eof;
        bool clamped;

        [[nodiscard]] bool at_end() const noexcept { return pos == size; }

        [[nodiscard]] unsigned char byte() const noexcept {
            return static_cast<unsigned char>(data[pos]);
        }
    };

    // A step to return, or nothing to continue in the new state.
    using outcome = std::optional<step>;

    // At the end of a chunk that is not the last: wait for more input, unless
    // the input budget hid the rest, which is the error.
    step starved(chunk const& c) noexcept {
        if (c.clamped) {
            return fail(c.pos, errc::input_limit_exceeded, base_ + c.pos);
        }
        return starve(c.pos);
    }

    outcome on_bom(chunk& c) noexcept {
        static constexpr std::array<unsigned char, 3> mark{0xEF, 0xBB, 0xBF};
        std::size_t taken = 0;
        while (held_count_ < 3 && !c.at_end() && c.byte() == mark[held_count_]) {
            held_[held_count_++] = c.data[c.pos++];
            ++taken;
        }
        if (held_count_ < 3 && c.at_end() && !c.eof) {
            return starved(c);
        }
        if (held_count_ == 3) {
            if (options_.dialect.bom == bom_policy::reject) {
                return fail(c.pos, errc::unexpected_bom, 0);
            }
            bom_ = true;
            data_start_ = 3;
        } else if (taken == held_count_) {
            // The bytes are in this argument: read them again as text.
            c.pos -= taken;
        } else {
            replay_ = held_count_;
        }
        held_count_ = 0;
        state_ = state::table;
        return std::nullopt;
    }

    step on_table(std::size_t pos) noexcept {
        start_event(event_kind::table_begin);
        event_.header = false;
        event_.bom = bom_;
        event_.offset = data_start_;
        state_ = state::row_start;
        return emit(pos);
    }

    // The end of input between records.
    step at_input_end(std::size_t pos, std::uint64_t at) noexcept {
        auto const& d = options_.dialect;
        if (rows_ == 0 && at == data_start_ && d.empty == empty_input::one_empty_field) {
            empty_row_ = true;
            return begin_row(pos, at);
        }
        if (rows_ == 0 && d.header == header_row::present) {
            return fail(pos, errc::missing_header, at);
        }
        start_event(event_kind::table_end);
        event_.header = false;
        event_.offset = at;
        event_.size = rows_;
        state_ = state::finished;
        return emit(pos);
    }

    outcome on_row_start(chunk& c) noexcept {
        if (replay_ != 0) {
            return begin_row(c.pos, 0);
        }
        auto const at = base_ + c.pos;
        if (c.at_end()) {
            return c.eof ? at_input_end(c.pos, at) : starved(c);
        }
        auto const& d = options_.dialect;
        auto const k = classes_[c.byte()];
        if (k == byte_class::lf && d.breaks == line_breaks::crlf) {
            return fail(c.pos, errc::bare_lf, at);
        }
        if (d.blanks == blank_lines::skip && (k == byte_class::cr || k == byte_class::lf)) {
            ++c.pos;
            if (k == byte_class::cr) {
                cr_at_ = at;
                state_ = state::skip_cr;
            }
            return std::nullopt;
        }
        return begin_row(c.pos, at);
    }

    outcome on_skip_cr(chunk& c) noexcept {
        if (c.at_end()) {
            return c.eof ? fail(c.pos, errc::bare_cr, cr_at_) : starved(c);
        }
        if (c.data[c.pos] != '\n') {
            return fail(c.pos, errc::bare_cr, cr_at_);
        }
        ++c.pos;
        state_ = state::row_start;
        return std::nullopt;
    }

    // Byte order mark candidates that were not a mark, held by an earlier
    // step: they start the first, unquoted field.
    step on_replay(std::size_t pos) noexcept {
        open_field(0, false);
        auto const room = header_row() ? header_.room(options_.limits.max_header_bytes) : unbounded;
        for (std::size_t i = 0; i < replay_; ++i) {
            if (auto const e = admit(i, true); e != errc::success) {
                return fail(pos, e, i);
            }
            if (i >= room) {
                return fail(pos, errc::header_limit_exceeded, i);
            }
            auto const b = static_cast<unsigned char>(held_[i]);
            bool const valid =
                classes_[b] == byte_class::text || (i == 0 ? utf8_.lead(b) : utf8_.next(b));
            if (!valid) {
                return fail(pos, errc::invalid_utf8, i);
            }
        }
        auto const piece = std::string_view(held_.data(), replay_);
        replay_ = 0;
        state_ = state::unquoted;
        return part(pos, piece, 0);
    }

    // An empty field before a line break or the end of input.
    step empty_last_field(std::size_t pos, std::uint64_t at) noexcept {
        if (field_ > 0 && options_.dialect.terminal == terminal_empty::reject) {
            return fail(pos, errc::trailing_delimiter, delimiter_at_);
        }
        open_field(at, false);
        return end_field(pos, {}, at, at, state::row_tail);
    }

    // An empty field before a delimiter.
    step empty_delimited_field(std::size_t pos, std::uint64_t at) noexcept {
        open_field(at, false);
        if (auto const e = admit(at, false); e != errc::success) {
            return fail(pos, e, at);
        }
        delimiter_at_ = at;
        return end_field(pos + 1, {}, at, at, state::field_start);
    }

    outcome open_quoted(chunk& c, std::uint64_t at) noexcept {
        open_field(at, true);
        if (auto const e = admit(at, true); e != errc::success) {
            return fail(c.pos, e, at);
        }
        ++c.pos;
        piece_begin_ = c.pos;
        state_ = state::quoted;
        return std::nullopt;
    }

    outcome on_field_start(chunk& c) noexcept {
        if (field_ >= options_.limits.max_fields) {
            return fail(c.pos, errc::too_many_fields, delimiter_at_);
        }
        if (options_.dialect.ragged == ragged_rows::reject && rows_ > 0 && field_ >= expected_) {
            return fail(c.pos, errc::field_count_mismatch, delimiter_at_);
        }
        if (replay_ != 0) {
            return on_replay(c.pos);
        }
        auto const at = base_ + c.pos;
        if (c.at_end()) {
            return c.eof ? empty_last_field(c.pos, at) : starved(c);
        }
        switch (classes_[c.byte()]) {
            case byte_class::quote: return open_quoted(c, at);
            case byte_class::delimiter: return empty_delimited_field(c.pos, at);
            case byte_class::cr:
            case byte_class::lf: return empty_last_field(c.pos, at);
            default:
                open_field(at, false);
                piece_begin_ = c.pos;
                state_ = state::unquoted;
                return on_unquoted(c);
        }
    }

    step on_unquoted(chunk& c) noexcept {
        auto const end = scan_end(c.size);
        errc code{};
        auto k = scan(c.data, c.pos, end, false, code);
        if (code != errc::success) {
            return fail(c.pos, code, base_ + c.pos);
        }
        if (c.pos == end && end < c.size) {
            // The next byte lies past a budget: only a field end is admissible.
            auto const at = base_ + c.pos;
            if (at >= record_stop_) {
                return fail(c.pos, errc::record_limit_exceeded, at);
            }
            k = classes_[c.byte()];
            bool const ends = utf8_.need == 0 && (k == byte_class::delimiter ||
                                                  k == byte_class::cr || k == byte_class::lf);
            if (!ends) {
                return fail(c.pos, budget_error(at), at);
            }
        }
        if (k == byte_class::quote) {
            return fail(c.pos, errc::quote_in_unquoted_field, base_ + c.pos);
        }
        auto const piece = std::string_view(c.data + piece_begin_, c.pos - piece_begin_);
        auto const piece_at = base_ + piece_begin_;
        if (c.at_end() && !c.eof) {
            return c.clamped || piece.empty() ? starved(c) : part(c.pos, piece, piece_at);
        }
        if (utf8_.need != 0) {
            return fail(c.pos, errc::invalid_utf8, base_ + c.pos);
        }
        if (!c.at_end() && k == byte_class::delimiter) {
            delimiter_at_ = base_ + c.pos;
            return end_field(c.pos + 1, piece, piece_at, base_ + c.pos, state::field_start);
        }
        return end_field(c.pos, piece, piece_at, base_ + c.pos, state::row_tail);
    }

    outcome on_quoted(chunk& c) noexcept {
        auto const end = scan_end(c.size);
        errc code{};
        auto k = scan(c.data, c.pos, end, true, code);
        if (code != errc::success) {
            return fail(c.pos, code, base_ + c.pos);
        }
        if (c.pos == end && end < c.size) {
            // Past a budget. The header budget counts unescaped bytes, so a
            // quote, which closes the field or starts a pair, is admissible.
            auto const at = base_ + c.pos;
            auto const e = budget_error(at);
            k = classes_[c.byte()];
            if (e != errc::header_limit_exceeded || utf8_.need != 0 || k != byte_class::quote) {
                return fail(c.pos, e, at);
            }
        }
        if (k == byte_class::quote) {
            piece_end_ = c.pos;
            ++c.pos;
            state_ = state::quote_pending;
            return std::nullopt;
        }
        // The chunk ended inside the quotes.
        if (c.eof) {
            return fail(c.pos, errc::unterminated_quote, field_begin_);
        }
        if (c.clamped || c.pos == piece_begin_) {
            return starved(c);
        }
        return part(c.pos, std::string_view(c.data + piece_begin_, c.pos - piece_begin_),
                    base_ + piece_begin_);
    }

    // A second quote after a quote: deliver the piece before the pair first;
    // the second quote then starts the next piece.
    outcome doubled_quote(chunk& c, std::string_view piece, std::uint64_t piece_at) noexcept {
        if (!piece.empty()) {
            piece_begin_ = piece_end_;
            return part(c.pos, piece, piece_at);
        }
        auto const at = base_ + c.pos;
        if (auto const e = admit(at, true); e != errc::success) {
            return fail(c.pos, e, at);
        }
        // The second quote is one unescaped byte of a header name.
        if (header_row() && header_.room(options_.limits.max_header_bytes) == 0) {
            return fail(c.pos, errc::header_limit_exceeded, at);
        }
        ++escapes_;
        piece_begin_ = c.pos;
        ++c.pos;
        state_ = state::quoted;
        return std::nullopt;
    }

    outcome on_quote_pending(chunk& c) noexcept {
        auto const piece = std::string_view(c.data + piece_begin_, piece_end_ - piece_begin_);
        auto const piece_at = base_ + piece_begin_;
        auto const at = base_ + c.pos;
        if (c.at_end()) {
            if (c.eof) {
                return end_field(c.pos, piece, piece_at, at, state::row_tail);
            }
            if (c.clamped || piece.empty()) {
                return starved(c);
            }
            piece_begin_ = piece_end_;
            return part(c.pos, piece, piece_at);
        }
        switch (classes_[c.byte()]) {
            case byte_class::quote: return doubled_quote(c, piece, piece_at);
            case byte_class::delimiter:
                if (auto const e = admit(at, false); e != errc::success) {
                    return fail(c.pos, e, at);
                }
                delimiter_at_ = at;
                return end_field(c.pos + 1, piece, piece_at, at, state::field_start);
            case byte_class::cr:
            case byte_class::lf: return end_field(c.pos, piece, piece_at, at, state::row_tail);
            default: return fail(c.pos, errc::unexpected_after_quote, at);
        }
    }

    outcome on_row_tail(chunk& c) noexcept {
        auto const at = base_ + c.pos;
        if (c.at_end()) {
            if (!c.eof) {
                return starved(c);
            }
            if (options_.dialect.last == final_break::required && !empty_row_) {
                return fail(c.pos, errc::missing_final_terminator, at);
            }
            return end_row(c.pos, terminator::none, at);
        }
        if (auto const e = admit(at, false); e != errc::success) {
            return fail(c.pos, e, at);
        }
        if (c.data[c.pos] == '\r') {
            cr_at_ = at;
            ++c.pos;
            state_ = state::cr_pending;
            return std::nullopt;
        }
        // Only a line feed is left: every path here stops before CR, LF or the end.
        if (options_.dialect.breaks == line_breaks::crlf) {
            return fail(c.pos, errc::bare_lf, at);
        }
        return end_row(c.pos + 1, terminator::lf, at + 1);
    }

    step on_cr_pending(chunk const& c) noexcept {
        auto const at = base_ + c.pos;
        if (c.at_end()) {
            return c.eof ? fail(c.pos, errc::bare_cr, cr_at_) : starved(c);
        }
        if (c.data[c.pos] != '\n') {
            return fail(c.pos, errc::bare_cr, cr_at_);
        }
        if (auto const e = admit(at, false); e != errc::success) {
            return fail(c.pos, e, at);
        }
        return end_row(c.pos + 1, terminator::crlf, at + 1);
    }

    outcome dispatch(chunk& c) noexcept {
        switch (state_) {
            case state::start:
                state_ = options_.dialect.bom == bom_policy::accept ? state::table : state::bom;
                return std::nullopt;
            case state::bom: return on_bom(c);
            case state::table: return on_table(c.pos);
            case state::row_start: return on_row_start(c);
            case state::skip_cr: return on_skip_cr(c);
            case state::field_start: return on_field_start(c);
            case state::unquoted: return on_unquoted(c);
            case state::quoted: return on_quoted(c);
            case state::quote_pending: return on_quote_pending(c);
            case state::row_tail: return on_row_tail(c);
            case state::cr_pending: return on_cr_pending(c);
            case state::finished: return starve(c.pos);
            case state::failed: break;
        }
        return step{.consumed = c.pos, .what = signal::error};
    }

public:
    /** Prepare a recognizer for one table.
        @param options Dialect and budgets; an invalid dialect fails the first step.
        @param resource Resource for the header names; it outlives the recognizer.
    */
    explicit machine(parse_options const& options,
                     std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : options_(options), header_(resource) {
        invalid_ = validate(options_.dialect);
        for (std::size_t b = 0; b < classes_.size(); ++b) {
            classes_[b] = classify(static_cast<unsigned char>(b), options_.dialect);
        }
    }

    /** The options in effect.
        @return The options given at construction.
    */
    [[nodiscard]] parse_options const& options() const noexcept { return options_; }

    /** Forget the table and start again, keeping options and capacity. */
    void reset() noexcept {
        header_.clear();
        event_ = {};
        failure_ = {};
        state_ = state::start;
        base_ = data_start_ = rows_ = field_ = expected_ = 0;
        record_begin_ = record_stop_ = field_begin_ = field_stop_ = 0;
        field_size_ = escapes_ = delimiter_at_ = cr_at_ = 0;
        piece_begin_ = piece_end_ = 0;
        utf8_ = {};
        held_count_ = replay_ = 0;
        quoted_ = bom_ = empty_row_ = false;
    }

    /** The event of the last step that returned signal::event.
        @return Valid until the next step; pieces borrow that step's input or the recognizer.
    */
    [[nodiscard]] event const& current() const noexcept { return event_; }

    /** The failure of the last step that returned signal::error.
        @return The located diagnostic, sticky until reset.
    */
    [[nodiscard]] diagnostic const& failure() const noexcept { return failure_; }

    /** Whether table_end was produced. */
    [[nodiscard]] bool finished() const noexcept { return state_ == state::finished; }

    /** Whether a failure is stored. */
    [[nodiscard]] bool failed() const noexcept { return state_ == state::failed; }

    /** Where the recognizer stands, or where it failed.
        @return Offset of the next byte, current record and field index.
    */
    [[nodiscard]] position location() const noexcept {
        if (state_ == state::failed) {
            return failure_.where;
        }
        return {.offset = base_, .row = rows_, .field = field_};
    }

    /** Header names read so far; complete once the header's row_end was produced.
        @return Owned names, empty without a header.
    */
    [[nodiscard]] header_names const& header() const noexcept { return header_; }

    /** Examine input and stop after at most one event.

        @param input The next bytes; borrowed during this call. A piece of the
        event can borrow it until the next call.
        @param last True when no byte follows input.
        @return The bytes consumed and what was produced. With last true a step
        never returns need_input.
    */
    step next(std::string_view input, bool last) noexcept {
        if (state_ == state::failed) {
            return {.consumed = 0, .what = signal::error};
        }
        if (state_ == state::finished) {
            return {.consumed = 0, .what = signal::need_input};
        }
        if (invalid_ != errc::success) {
            return fail(0, invalid_, 0);
        }
        // The input budget hides the bytes past it; reaching them is the error.
        auto const room = options_.limits.max_input_bytes - base_;
        bool const clamped = input.size() > room;
        chunk c{
            .data = input.data(),
            .size = clamped ? static_cast<std::size_t>(room) : input.size(),
            .pos = 0,
            .eof = last && !clamped,
            .clamped = clamped,
        };
        piece_begin_ = piece_end_ = 0;
        for (;;) {
            if (auto const r = dispatch(c)) {
                return *r;
            }
        }
    }
};

}  // namespace webcpp::data_formats::csv::detail

#endif  // WEBCPP_DATA_FORMATS_CSV_DETAIL_MACHINE_HPP
