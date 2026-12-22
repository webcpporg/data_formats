// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Native CSV measurements: every reading and writing path over the same
// deterministic tables, with the direct native loops beside the shared Wire
// paths. Not a test: run it from run.sh in a release build.

#include "../samples.hpp"

#include <webcpp/data_formats/csv.hpp>
#include <webcpp/data_formats/csv/codecs.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/describe.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace wire = webcpp::wire;
using code = boost::system::error_code;

namespace {

struct item {
    std::string name;
    std::uint64_t size{};
    double ratio{};
    std::string note;
    bool operator==(item const&) const = default;
};
BOOST_DESCRIBE_STRUCT(item, (), (name, size, ratio, note))

using items = std::vector<item>;

// splitmix64; the seed spells "csv-benc".
struct generator {
    std::uint64_t state = 0x6373762D62656E63ULL;

    std::uint64_t next() {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }
};

// rows records; quoted selects how often a note needs quotes (in percent).
items make_items(std::size_t rows, unsigned quoted) {
    generator g;
    items out;
    out.reserve(rows);
    for (std::size_t i = 0; i < rows; ++i) {
        item it;
        it.name = "file-" + std::to_string(i) + ".dat";
        it.size = g.next() % 100000000U;
        it.ratio = static_cast<double>(g.next() % 1000000U) / 1024.0;
        it.note = "plain note number " + std::to_string(g.next() % 1000U);
        if (g.next() % 100U < quoted) {
            it.note += ", with a comma and a \"quote\"";
        }
        out.push_back(std::move(it));
    }
    return out;
}

void require(bool ok, char const* what) {
    if (!ok) {
        std::cerr << "check failed: " << what << '\n';
        std::exit(1);
    }
}

// Keep a value observable so that the optimizer cannot drop the work.
void observe(std::uint64_t v) {
    static std::uint64_t volatile sink_value = 0;
    sink_value = sink_value + v;
}

struct counter {
    std::uint64_t fields{};
    std::uint64_t bytes{};

    static bool on_table_begin(code& /*ec*/) { return true; }

    bool on_table_end(std::uint64_t n, code& /*ec*/) {
        bytes += n;
        return true;
    }

    static bool on_row_begin(std::uint64_t /*row*/, code& /*ec*/) { return true; }

    static bool on_row_end(std::uint64_t /*row*/, std::uint64_t /*n*/, code& /*ec*/) {
        return true;
    }

    bool on_field_part(std::string_view s, std::uint64_t /*n*/, code& /*ec*/) {
        bytes += s.size();
        return true;
    }

    bool on_field(std::string_view s, std::uint64_t /*n*/, code& /*ec*/) {
        bytes += s.size();
        ++fields;
        return true;
    }
};

struct wire_counter {
    std::uint64_t texts{};

    wire::flow operator()(wire::event const& e, code& /*ec*/) {
        texts += e.kind == wire::event_kind::text ? 1 : 0;
        return wire::flow::next;
    }
};

void measure_parsers(sample::workload const& group, auto const& text,
                     csv::parse_options const& parsing, auto const& check_events) {
    group.measure("parser_events", [&](bool verify) {
        csv::basic_parser<counter> p(parsing);
        code e;
        auto const consumed = p.write_some(false, text, e);
        if (verify) {
            require(consumed == group.bytes, "parser consumption");
        }
        require(!e && p.done(), "parser events");
        if (verify) {
            check_events(p.handler());
        }
        observe(p.handler().fields);
    });
    group.measure("parser_events_4k", [&](bool verify) {
        csv::basic_parser<counter> p(parsing);
        code e;
        std::string_view rest = text;
        while (!rest.empty()) {
            auto const n = std::min<std::size_t>(rest.size(), 4096);
            auto const consumed = p.write_some(true, rest.substr(0, n), e);
            if (verify) {
                require(!e && consumed == n, "parser fragment consumption");
            }
            rest.remove_prefix(n);
        }
        auto const consumed = p.write_some(false, std::string_view(), e);
        if (verify) {
            require(consumed == 0, "parser final consumption");
        }
        require(!e && p.done(), "parser events");
        if (verify) {
            check_events(p.handler());
        }
        observe(p.handler().fields);
    });
}

void measure_cursors(sample::workload const& group, auto const& text,
                     csv::parse_options const& parsing, std::size_t fields) {
    group.measure("cursor_native", [&](bool verify) {
        code e;
        csv::cursor c(text, e, parsing);
        std::uint64_t n = 0;
        while (!c.done()) {
            n += c.current().kind == csv::event_kind::field_end ? 1 : 0;
            c.next(e);
        }
        require(!e && (!verify || n == fields), "cursor");
        observe(n);
    });
    group.measure("cursor_wire_drive", [&](bool verify) {
        code e;
        csv::wire_cursor c(text, e, parsing);
        wire_counter v;
        auto const status = wire::drive(c, v, e);
        require(!e && (!verify ||
                       (status == wire::drive_status::completed && c.done() && v.texts == fields)),
                "wire cursor");
        observe(v.texts);
    });
}

void run(char const* corpus, items const& data) {
    code ec;
    auto const text_result = webcpp::codecs::encode(csv::format(), data);
    require(text_result.has_value(), "encode");
    auto const& text = *text_result;
    csv::read_options const read;
    csv::parse_options const& parsing = read.parsing;
    std::size_t const rows = data.size();

    // Every path reads the same table back; the checks run before any timing.
    items typed;
    ec = webcpp::codecs::decode_into(csv::format(), text, typed).error();
    require(!ec && typed == data, "decode_into");
    auto doc = csv::parse_view(text, parsing);
    require(doc.has_value() && doc->rows().size() == rows, "parse_view");
    items projected;
    csv::adapters::project(*doc, projected, ec);
    require(!ec && projected == data, "project");
    std::string direct;
    {
        csv::string_sink sink(direct);
        csv::encoder e(sink, csv::encode_options{.dialect = csv::table_dialect});
        require(csv::adapters::write(e, data).has_value(), "write");
    }
    require(direct == text, "write equals encode");
    auto const fields = (rows + 1) * 4;
    std::size_t field_bytes = 0;
    for (auto const row : doc->records()) {
        require(row.size() == 4, "row width");
        for (auto const field : row) {
            field_bytes += field.size();
        }
    }
    auto const check_events = [&](counter const& counts) {
        require(counts.fields == fields && counts.bytes == field_bytes + rows + 1,
                "parser field totals");
    };
    auto const bytes = text.size();
    sample::workload const group{.name = corpus, .bytes = bytes, .iterations = 1};
    group.conversions<csv::serializer>(csv::format(), text, data);
    measure_parsers(group, text, parsing, check_events);
    measure_cursors(group, text, parsing, fields);
    auto const check_view = [&](auto const& table) {
        require(table.record_count() == rows + 1 && table.field_count() == fields, "index shape");
        items out;
        code error;
        csv::adapters::project(table, out, error);
        require(!error && out == data, "index values");
    };
    group.measure("view_index", [&](bool verify) {
        auto d = csv::parse_view(text, parsing);
        require(d.has_value(), "view");
        if (verify) {
            check_view(*d);
        }
        sample::retain(*d);
        observe(d->field_count());
    });
    std::vector<csv::views::row_record> row_slots(rows + 1);
    std::vector<csv::views::field_record> field_slots((rows + 1) * 4);
    group.measure("view_fixed", [&](bool verify) {
        auto d = csv::parse_view(text, row_slots, field_slots, parsing);
        require(d.has_value(), "view");
        if (verify) {
            check_view(*d);
        }
        sample::retain(*d);
        observe(d->field_count());
    });
    group.measure("project_only", [&](bool verify) {
        items out;
        code e;
        csv::adapters::project(*doc, out, e);
        require(!e && (!verify || out == data), "reused projection");
        sample::retain(out);
        observe(out.size());
    });
    group.measure("encoder_native", [&](bool verify) {
        std::string out;
        out.reserve(bytes);
        csv::string_sink sink(out);
        csv::encoder e(sink, csv::encode_options{.dialect = csv::table_dialect});
        std::array<char, 32> number{};
        static_cast<void>(e.begin_table());
        static_cast<void>(e.row({"name", "size", "ratio", "note"}));
        for (auto const& it : data) {
            static_cast<void>(e.begin_row());
            static_cast<void>(e.field(it.name));
            auto r =
                boost::charconv::to_chars(number.data(), number.data() + number.size(), it.size);
            static_cast<void>(e.field(std::string_view(number.data(), r.ptr - number.data())));
            r = boost::charconv::to_chars(number.data(), number.data() + number.size(), it.ratio);
            static_cast<void>(e.field(std::string_view(number.data(), r.ptr - number.data())));
            static_cast<void>(e.field(it.note));
            static_cast<void>(e.end_row());
        }
        require(e.end_table() && (!verify || out == text), "native encoder");
        sample::retain(out);
        observe(out.size());
    });
    group.measure("write_wire", [&](bool verify) {
        std::string out;
        out.reserve(bytes);
        csv::string_sink sink(out);
        csv::encoder e(sink, csv::encode_options{.dialect = csv::table_dialect});
        require(csv::adapters::write(e, data) && (!verify || out == text), "wire encoder");
        sample::retain(out);
        observe(out.size());
    });
}

}  // namespace

// An escaping exception invalidates the run. Preserve the benchmark's process failure.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    if (!sample::begin<csv::basic_parser<counter>, csv::cursor, csv::views::field_record,
                       csv::serializer>(argc, argv)) {
        return 0;
    }
    run("plain", make_items(20000, 0));
    run("quoted", make_items(20000, 30));
}
