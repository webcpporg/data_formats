// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_BASIC_PARSER_HPP
#define WEBCPP_DATA_FORMATS_CSV_BASIC_PARSER_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/detail/machine.hpp>
#include <webcpp/data_formats/csv/diagnostic.hpp>
#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/events.hpp>
#include <webcpp/data_formats/csv/options.hpp>

#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace webcpp::data_formats::csv {

/** The raw coordinates of a complete field, for handlers that want them. */
struct field_info {
    /** Absolute offset of the opening quote or of the first byte. */
    std::uint64_t begin{};
    /** Exclusive absolute end of the raw field, after its closing quote. */
    std::uint64_t end{};
    /** Zero-based record index, the header included. */
    std::uint64_t row{};
    /** Zero-based field index. */
    std::uint64_t field{};
    /** Doubled quotes in the field. */
    std::uint64_t escapes{};
    /** Whether the field is enclosed in quotes. */
    bool quoted{};
    /** Whether the record is the header. */
    bool header{};
};

/** A receiver of the named callbacks of basic_parser.

    Every callback returns false or sets the error code to stop the parse
    with a sticky failure. A piece expires when its callback returns. The
    optional `on_field_end(field_info const&, error_code&)` follows each
    `on_field` with the raw coordinates of the field. The optional
    `bool take_pause()` is asked after every successful callback: true
    pauses the parse right after that event, and the handler clears its
    request when it answers.
    @tparam H Handler type.
*/
template <class H>
concept named_handler =
    requires(H& h, std::string_view s, std::uint64_t i, boost::system::error_code& ec) {
        { h.on_table_begin(ec) } -> std::convertible_to<bool>;
        { h.on_table_end(i, ec) } -> std::convertible_to<bool>;
        { h.on_row_begin(i, ec) } -> std::convertible_to<bool>;
        { h.on_row_end(i, i, ec) } -> std::convertible_to<bool>;
        { h.on_field_part(s, i, ec) } -> std::convertible_to<bool>;
        { h.on_field(s, i, ec) } -> std::convertible_to<bool>;
    };

/** A receiver of the native events of basic_parser, each with all its coordinates.

    `on_event(event const&, error_code&)` receives every event in input
    order, as the cursor presents them; the event and its piece expire when
    the call returns. A handler with on_event receives no named callback.
    @tparam H Handler type.
*/
template <class H>
concept event_handler = requires(H& h, event const& e, boost::system::error_code& ec) {
    { h.on_event(e, ec) } -> std::convertible_to<bool>;
};

/** A handler of basic_parser: named callbacks or native events.
    @tparam H Handler type.
*/
template <class H>
concept parser_handler = named_handler<H> || event_handler<H>;

/** Deliver incremental CSV events to named callbacks without building a value.

    The parser owns its handler and steps the shared recognizer: any split
    of the input gives the same callbacks up to piece boundaries, and the
    same failure at the same position. Callback spans expire when the
    callback returns. A table ends only with the last write (`more` false);
    once done, a write consumes nothing and leaves any suffix to the caller.
    The first failure persists until reset() or fail(). A handler that asks
    for a pause stops a write right after an event; the write returns the
    bytes consumed through that event and the next write resumes with the
    following bytes, delivering no event twice.

    Callbacks, in order: `on_table_begin(ec)`; per record
    `on_row_begin(row, ec)`, per field zero or more
    `on_field_part(piece, n, ec)` and one `on_field(piece, n, ec)` where `n`
    counts the unescaped bytes of the field so far, this piece included,
    then `on_row_end(row, fields, ec)`; finally `on_table_end(records, ec)`.
    Every count and index is a std::uint64_t on every target, because a
    streamed table is not bounded by the address space. A handler with
    `on_event` receives the same events as native event structures instead,
    offsets and indices included. A failure of the handler is located at the
    event it refused: the offset of the piece, of the raw field, of the
    record or of the end of input, and for row_end the end of the record's
    data, where the recognizer also locates a record that fails as a whole.
    @tparam Handler Receiver satisfying parser_handler.
*/
template <parser_handler Handler>
class basic_parser {
    using code = boost::system::error_code;

    Handler handler_;
    detail::machine machine_;
    code error_;
    // Where the handler refused an event, when it did.
    std::optional<position> refused_;
    bool done_{};

    // The position of an event a handler refuses.
    static position where(event const& e) noexcept {
        auto const offset =
            e.kind == event_kind::row_end ? e.end - csv::length(e.terminator) : e.offset;
        return {.offset = offset, .row = e.row, .field = e.field};
    }

    bool deliver(event const& e, code& ec) {
        if constexpr (event_handler<Handler>) {
            return handler_.on_event(e, ec);
        } else {
            return deliver_named(e, ec);
        }
    }

    bool deliver_named(event const& e, code& ec) {
        switch (e.kind) {
            case event_kind::table_begin: return handler_.on_table_begin(ec);
            case event_kind::row_begin: return handler_.on_row_begin(e.row, ec);
            case event_kind::field_part: return handler_.on_field_part(e.data, e.size, ec);
            case event_kind::field_end: {
                if (!handler_.on_field(e.data, e.size, ec) || ec) {
                    return false;
                }
                // An else, not a return after the branch, which MSVC's C4702 calls unreachable.
                if constexpr (requires {
                                  handler_.on_field_end(std::declval<field_info const&>(), ec);
                              }) {
                    return handler_.on_field_end(
                        field_info{
                            .begin = e.offset,
                            .end = e.end,
                            .row = e.row,
                            .field = e.field,
                            .escapes = e.escapes,
                            .quoted = e.quoted,
                            .header = e.header,
                        },
                        ec);
                } else {
                    return true;
                }
            }
            case event_kind::row_end: return handler_.on_row_end(e.row, e.field, ec);
            case event_kind::table_end: return handler_.on_table_end(e.size, ec);
        }
        return true;
    }

public:
    /** Construct a parser and its handler.
        @tparam Args Types of the handler constructor arguments.
        @param options Dialect and budgets; an invalid dialect fails the first write.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    explicit basic_parser(parse_options const& options, Args&&... args)
        : handler_(std::forward<Args>(args)...), machine_(options) {}

    /** Construct a parser whose header names use a memory resource.
        @tparam Args Types of the handler constructor arguments.
        @param options Dialect and budgets.
        @param resource Resource for the header names, kept alive by the caller.
        @param args Arguments forwarded to the handler constructor.
    */
    template <class... Args>
    basic_parser(parse_options const& options, std::pmr::memory_resource* resource, Args&&... args)
        : handler_(std::forward<Args>(args)...), machine_(options, resource) {}

    /** A parser bound to its handler cannot be copied. */
    basic_parser(basic_parser const&) = delete;
    /** A parser bound to its handler cannot be copy-assigned. */
    basic_parser& operator=(basic_parser const&) = delete;

    /** Access the handler.
        @return A reference valid across resets until destruction.
    */
    Handler& handler() noexcept { return handler_; }

    /** Inspect the handler.
        @return A reference valid across resets until destruction.
    */
    [[nodiscard]] Handler const& handler() const noexcept { return handler_; }

    /** Whether the table is complete: the last write succeeded and table_end was delivered.
        @return True until reset.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** The stored failure.
        @return The sticky error, or success.
    */
    [[nodiscard]] code last_error() const noexcept { return error_; }

    /** Where the parser stands, or where the stored failure was detected.

        A failure of the recognizer is located where it found the input
        malformed; a failure of the handler at the event it refused, so a
        field that does not convert is located at its raw slice.
        @return Absolute offset, record and field.
    */
    [[nodiscard]] position location() const noexcept {
        return refused_ ? *refused_ : machine_.location();
    }

    /** Header names read so far, owned by the parser.

        Complete after the header record's on_row_end; empty without a header.
        @return The number of names.
    */
    [[nodiscard]] std::size_t header_size() const noexcept { return machine_.header().size(); }

    /** One header name.
        @param i Index below header_size().
        @return Its unescaped bytes, valid until the next write or reset.
    */
    [[nodiscard]] std::string_view header_name(std::size_t i) const noexcept {
        return machine_.header()[i];
    }

    /** Start a new table, keeping the handler, the options and capacity. */
    void reset() noexcept {
        machine_.reset();
        error_.clear();
        refused_.reset();
        done_ = false;
    }

    /** Store a failure, preventing further consumption until reset.

        location() then tells where the parser stands.
        @param ec Reason; an empty code selects handler_error.
    */
    void fail(code ec) noexcept {
        error_ = ec ? ec : make_error_code(errc::handler_error);
        refused_.reset();
        done_ = false;
    }

    /** Consume a chunk of the table.

        Every byte of a chunk is consumed unless a failure occurs or the
        handler pauses. A chunk may be empty. Bytes the recognizer holds
        across chunks are copied.
        @param more False if this is the last chunk.
        @param data Chunk borrowed only during this call.
        @param size Byte count, embedded zeroes included.
        @param ec The first failure of this write or the stored one, cleared on success.
        @return Bytes consumed, including bytes delivered to a rejecting callback.
        @pre data points to at least size bytes when size is nonzero; a callback
        neither reenters nor resets the parser.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, code& ec) {
        if (error_) {
            ec = error_;
            return 0;
        }
        ec.clear();
        if (done_) {
            return 0;
        }
        auto const input = (size != 0u) ? std::string_view(data, size) : std::string_view{};
        std::size_t total = 0;
        for (;;) {
            auto const s = machine_.next(input.substr(total), !more);
            total += s.consumed;
            if (s.what == detail::signal::need_input) {
                return total;
            }
            if (s.what == detail::signal::error) {
                error_ = machine_.failure().code;
                ec = error_;
                return total;
            }
            code h;
            bool const ok = deliver(machine_.current(), h);
            if (!ok || h) {
                fail(h);
                refused_ = where(machine_.current());
                ec = error_;
                return total;
            }
            if (machine_.finished()) {
                done_ = true;
                return total;
            }
            if constexpr (requires { handler_.take_pause(); }) {
                if (handler_.take_pause()) {
                    return total;
                }
            }
        }
    }

    /** Consume a chunk given as characters.
        @param more False if this is the last chunk.
        @param chunk Bytes borrowed only during this call.
        @param ec The first failure or the stored one, cleared on success.
        @return Bytes consumed.
    */
    std::size_t write_some(bool more, std::string_view chunk, code& ec) {
        return write_some(more, chunk.data(), chunk.size(), ec);
    }

    /** Consume a chunk and report through a standard error code.
        @param more False if this is the last chunk.
        @param data Chunk borrowed only during this call.
        @param size Byte count.
        @param ec The first failure or the stored one, cleared on success.
        @return Bytes consumed.
    */
    std::size_t write_some(bool more, char const* data, std::size_t size, std::error_code& ec) {
        code tmp;
        auto const n = write_some(more, data, size, tmp);
        ec = tmp;
        return n;
    }
};

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_BASIC_PARSER_HPP
