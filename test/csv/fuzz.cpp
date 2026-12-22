// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Fuzz entry point. The first byte selects the dialect, the second the
// dialect's remaining choices and a split point; the rest is the table. The
// push parser (whole and split), the cursor and the views must agree on
// acceptance, values, raw slices and failure positions, every slice must lie
// inside the input, an accepted table must survive a round trip through the
// encoder, the typed reader of a row table must agree with the parser, and
// the typed readers of the parser and of the index must convert numbers alike.
// Any disagreement aborts.

#include <webcpp/data_formats/csv/codecs.hpp>
#include "../support/result.hpp"

#include <webcpp/data_formats/csv.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace csv = webcpp::data_formats::csv;
using boost::system::error_code;
using table = std::vector<std::vector<std::string>>;

void require(bool ok) {
    if (!ok) {
        std::abort();
    }
}

void field_line(std::string& t, std::string_view value, std::uint64_t begin, std::uint64_t end,
                bool quoted, std::uint64_t escapes) {
    t += "F" + std::to_string(begin) + "," + std::to_string(end) + (quoted ? "q" : "u") +
         std::to_string(escapes) + ":" + std::to_string(value.size()) + ":";
    t += value;
}

void failure_line(std::string& t, error_code ec, csv::position p) {
    t = "E" + std::to_string(ec.value()) + "@" + std::to_string(p.offset) + "," +
        std::to_string(p.row) + "," + std::to_string(p.field);
}

struct recorder {
    std::string t;
    std::string pending;
    table values;

    static bool on_table_begin(error_code& /*unused*/) { return true; }

    bool on_table_end(std::uint64_t n, error_code& /*unused*/) {
        t += "T" + std::to_string(n);
        return true;
    }

    bool on_row_begin(std::uint64_t /*unused*/, error_code& /*unused*/) {
        t += 'R';
        values.emplace_back();
        return true;
    }

    bool on_row_end(std::uint64_t /*unused*/, std::uint64_t n, error_code& /*unused*/) {
        t += "/" + std::to_string(n);
        return true;
    }

    bool on_field_part(std::string_view s, std::uint64_t n, error_code& /*unused*/) {
        require(!s.empty());
        pending += s;
        require(n == pending.size());
        return true;
    }

    bool on_field(std::string_view s, std::uint64_t n, error_code& /*unused*/) {
        pending += s;
        require(n == pending.size());
        return true;
    }

    bool on_field_end(csv::field_info const& f, error_code& /*unused*/) {
        field_line(t, pending, f.begin, f.end, f.quoted, f.escapes);
        values.back().push_back(pending);
        pending.clear();
        return true;
    }
};

std::string by_parser(std::string_view in, csv::parse_options const& o, std::size_t split,
                      table* values) {
    csv::basic_parser<recorder> p(o);
    error_code ec;
    auto const k = split < in.size() ? split : in.size();
    auto const a = p.write_some(true, in.substr(0, k), ec);
    if (!ec) {
        require(a == k);
        auto const b = p.write_some(false, in.substr(k), ec);
        if (!ec) {
            require(b == in.size() - k && p.done());
        }
    }
    auto t = p.handler().t;
    if (ec) {
        failure_line(t, ec, p.location());
    } else if (values != nullptr) {
        *values = p.handler().values;
    }
    return t;
}

std::string by_cursor(std::string_view in, csv::parse_options const& o) {
    std::string t;
    std::string pending;
    error_code ec;
    csv::cursor c(in, ec, o);
    while (!ec && !c.done()) {
        auto const& e = c.current();
        switch (e.kind) {
            case csv::event_kind::row_begin: t += 'R'; break;
            case csv::event_kind::field_part: pending += e.data; break;
            case csv::event_kind::field_end: {
                pending += e.data;
                auto const f = c.field();
                require(e.end <= in.size() && e.offset <= e.end);
                require(f.encoded_bytes().data() == in.data() + e.offset);
                require(f.size() == pending.size() && f.equals(pending));
                field_line(t, pending, e.offset, e.end, e.quoted, e.escapes);
                pending.clear();
                break;
            }
            case csv::event_kind::row_end: t += "/" + std::to_string(e.field); break;
            case csv::event_kind::table_end: t += "T" + std::to_string(e.size); break;
            case csv::event_kind::table_begin: break;
        }
        c.next(ec);
    }
    if (ec) {
        failure_line(t, ec, c.location());
    }
    return t;
}

std::string by_views(std::string_view in, csv::parse_options const& o) {
    std::string t;
    auto doc = csv::parse_view(in, o);
    if (!doc) {
        failure_line(t, doc.error().code, doc.error().where);
        return t;
    }
    for (auto const row : doc->records()) {
        t += 'R';
        require(row.offset() <= in.size() && row.terminated_bytes().size() <= in.size());
        std::string value;
        for (auto const f : row) {
            value.clear();
            f.append_to(value);
            require(f.offset() + f.encoded_bytes().size() <= in.size());
            require(f.size() == value.size());
            if (auto c = f.contiguous()) {
                require(*c == value);
            }
            field_line(t, value, f.offset(), f.offset() + f.encoded_bytes().size(), f.is_quoted(),
                       f.escapes());
            if (!f.is_quoted() && !f.empty()) {
                (void)f.try_to_integer<std::int64_t>();
            }
        }
        t += "/" + std::to_string(row.size());
    }
    t += "T" + std::to_string(doc->record_count());
    return t;
}

csv::parse_options select(unsigned const a, unsigned const b) {
    csv::parse_options o;
    auto& d = o.dialect;
    d.breaks = ((a & 1U) != 0) ? csv::line_breaks::crlf_or_lf : csv::line_breaks::crlf;
    d.header = ((a & 2U) != 0) ? csv::header_row::present : csv::header_row::absent;
    d.bom = static_cast<csv::bom_policy>(((a >> 2U) & 3U) % 3U);
    d.blanks = ((a & 16U) != 0) ? csv::blank_lines::skip : csv::blank_lines::record;
    d.empty = ((a & 32U) != 0) ? csv::empty_input::one_empty_field : csv::empty_input::no_records;
    d.terminal = ((a & 64U) != 0) ? csv::terminal_empty::reject : csv::terminal_empty::field;
    d.ragged = ((a & 128U) != 0) ? csv::ragged_rows::allow : csv::ragged_rows::reject;
    d.text = static_cast<csv::text_validation>((b & 3U) % 3U);
    d.duplicates = ((b & 4U) != 0) ? csv::duplicate_headers::allow : csv::duplicate_headers::reject;
    d.last = ((b & 8U) != 0) ? csv::final_break::required : csv::final_break::optional;
    d.delimiter = ((b & 16U) != 0) ? ';' : ',';
    return o;
}

void round_trip(table const& values, csv::parse_options const& read, bool lf) {
    csv::encode_options o;
    o.dialect = read.dialect;
    if (lf && o.dialect.breaks == csv::line_breaks::crlf_or_lf) {
        o.terminator = csv::line_break::lf;
    }
    std::string out;
    csv::string_sink sink(out);
    csv::encoder e(sink, o);
    auto r = e.begin_table();
    for (auto const& row : values) {
        if (r) {
            r = e.begin_row();
        }
        for (auto const& f : row) {
            if (r) {
                r = e.field(f);
            }
        }
        if (r) {
            r = e.end_row();
        }
    }
    if (r) {
        r = e.end_table();
    }
    if (!r) {
        // Only an empty table under one_empty_field has no encoding.
        require(r.error() == csv::errc::empty_table && values.empty());
        return;
    }
    csv::parse_options again;
    again.dialect = read.dialect;
    table back;
    auto const t = by_parser(out, again, out.size(), &back);
    require(t.empty() || t[0] != 'E');
    require(back == values);
}

// The typed readers of the parser and of the index convert numbers alike: on
// a table the index accepts, both give the same rows or the same error; a
// table the index refuses, the parser refuses too (possibly earlier, at a
// field that does not convert).
template <class T>
void numbers(std::string_view in, csv::read_options const& r) {
    using rows = std::vector<std::vector<T>>;
    rows direct;
    error_code a;
    a = webcpp::codecs::decode_into(csv::format{.read = r}, in, direct).error();
    auto doc = csv::parse_view(in, r.parsing);
    if (!doc) {
        require(static_cast<bool>(a));
        return;
    }
    rows projected;
    error_code b;
    csv::adapters::project(*doc, projected, b, r);
    require(a == b);
    if (a) {
        return;
    }
    require(direct.size() == projected.size());
    for (std::size_t i = 0; i < direct.size(); ++i) {
        require(direct[i].size() == projected[i].size());
        for (std::size_t j = 0; j < direct[i].size(); ++j) {
            require(std::bit_cast<std::array<char, sizeof(T)>>(direct[i][j]) ==
                    std::bit_cast<std::array<char, sizeof(T)>>(projected[i][j]));
        }
    }
}

// The typed reader of a row table agrees with the parser on acceptance and
// values, and a row table written through the Wire traversal reads back.
void typed_rows(std::string_view in, csv::parse_options const& o, bool accepted,
                table const& values) {
    csv::read_options r;
    r.parsing = o;
    numbers<std::int64_t>(in, r);
    numbers<double>(in, r);
    table typed;
    error_code ec;
    ec = webcpp::codecs::decode_into(csv::format{.read = r}, in, typed).error();
    require(accepted == !ec);
    if (!accepted) {
        return;
    }
    require(typed == values);
    csv::write_options w;
    w.encoding.dialect = o.dialect;
    auto const text =
        test_support::take(webcpp::codecs::encode(csv::format{.write = w}, values), ec);
    if (ec) {
        // A table without records has no encoding under a header or one_empty_field.
        require(values.empty());
        return;
    }
    table back;
    ec = webcpp::codecs::decode_into(csv::format{.read = r}, text, back).error();
    require(!ec && back == values);
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size < 2 || size > 4096) {
        return 0;
    }
    unsigned const first = data[0];
    unsigned const second = data[1];
    auto const o = select(first, second);
    std::string_view const in(reinterpret_cast<char const*>(data + 2), size - 2);
    table values;
    auto const whole = by_parser(in, o, in.size(), &values);
    auto const split =
        by_parser(in, o, static_cast<std::size_t>(second >> 5U) * 3 % (in.size() + 1), nullptr);
    auto const pulled = by_cursor(in, o);
    auto const indexed = by_views(in, o);
    require(whole == split);
    require(whole == pulled);
    require(whole == indexed);
    bool const accepted = whole.empty() || whole[0] != 'E';
    if (accepted) {
        round_trip(values, o, (first & 1U) != 0);
    }
    typed_rows(in, o, accepted, values);
    return 0;
}
