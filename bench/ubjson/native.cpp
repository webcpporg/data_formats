// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Native UBJSON measurements: parser events, cursor traversal, view
// indexing, typed decode_into, projection, the push encoder, the pull
// serializer and a round trip, over deterministic corpora; plus the native
// direct loops (a hand-written handler that fills the manifest, a
// hand-written encoder loop) against the shared Wire paths that do the same
// work. Every operation is verified before it is timed. Not a test.
//
#include "../samples.hpp"

#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <webcpp/data_formats/ubjson.hpp>

#include <webcpp/wire/cursor.hpp>

#include <boost/describe.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ub = webcpp::data_formats::ubjson;
using code = boost::system::error_code;

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

namespace {

struct manifest {
    std::vector<file_entry> files;
    // Keep the wire image identical across native and Wasm standard libraries.
    std::map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

struct blob {
    std::string name;
    std::vector<std::byte> data;
    bool operator==(blob const&) const = default;
};
BOOST_DESCRIBE_STRUCT(blob, (), (name, data))

struct series {
    std::vector<double> samples;
    std::vector<std::int64_t> ids;
    bool operator==(series const&) const = default;
};
BOOST_DESCRIBE_STRUCT(series, (), (samples, ids))

/** The corpus generator: a 64-bit linear congruential sequence, seed 20261219. */
struct lcg {
    std::uint64_t state = 20261219;

    std::uint64_t next() {
        state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
        return state >> 11U;
    }
};

void require(bool ok, char const* what) {
    if (!ok) {
        std::cerr << "check failed: " << what << '\n';
        std::exit(1);
    }
}

std::uint64_t record_size(std::uint64_t value) {
    // The 53-bit generator reaches all fixed-width positive integer sizes.
    switch (value % 4) {
        case 0: return value % 256;
        case 1: return value % 30000;
        case 2: return value % 2000000000;
        default: return value;
    }
}

manifest make_records() {
    lcg g;
    manifest m;
    for (int i = 0; i < 1024; ++i) {
        std::array<char, 32> name{};
        auto const length = std::snprintf(name.data(), name.size(), "file-%04d.dat", i);
        require(length >= 0 && static_cast<std::size_t>(length) < name.size(), "record name");
        m.files.push_back({.name = name.data(), .size = record_size(g.next())});
    }
    for (int i = 0; i < 16; ++i) {
        m.tags["tag-" + std::to_string(i)] = "value-" + std::to_string(g.next() % 100000);
    }
    return m;
}

blob make_binary() {
    blob b{.name = "payload.bin", .data = {}};
    lcg g;
    b.data.resize(std::size_t{256} * 1024);
    for (auto& x : b.data) {
        x = static_cast<std::byte>(g.next());
    }
    return b;
}

series make_numbers() {
    lcg g;
    series s;
    constexpr auto center = static_cast<std::int64_t>(std::uint64_t{1} << 52U);
    for (int i = 0; i < 8192; ++i) {
        s.samples.push_back(static_cast<double>(g.next() % 1000000) / 1024.0);
        s.ids.push_back(static_cast<std::int64_t>(g.next()) - center);
    }
    return s;
}

template <class T>
void keep(T const& value) {
    asm volatile("" : : "r"(&value) : "memory");
}

/** Counts events and payload bytes; no conversion. */
struct counter {
    std::size_t events{}, payload{};

    static bool on_document_begin(code& /*ec*/) { return true; }

    static bool on_document_end(code& /*ec*/) { return true; }

    bool on_event(ub::event const& e, code& /*ec*/) {
        ++events;
        payload += e.data.size();
        return true;
    }
};

/** A hand-written native handler that fills the manifest from named callbacks. */
struct manifest_handler {
    manifest* out{};
    enum class at { root_key, files, entry_key, tags_key } where{};
    std::string key, text, map_key;
    std::uint64_t* number{};
    std::string* target{};
    int depth{};
    bool failed{};

    bool on_document_begin(code& /*ec*/) {
        out->files.clear();
        out->tags.clear();
        depth = 0;
        return true;
    }

    static bool on_document_end(code& /*ec*/) { return true; }

    static bool on_null(code& /*ec*/) { return false; }

    static bool on_bool(bool /*value*/, code& /*ec*/) { return false; }

    bool on_integer(std::int64_t v, ub::marker /*type*/, code& ec) {
        if (number == nullptr || v < 0) {
            ec = ub::errc::type_mismatch;
            return false;
        }
        *number = static_cast<std::uint64_t>(v);
        number = nullptr;
        return true;
    }

    static bool on_float32(float /*value*/, code& /*ec*/) { return false; }

    static bool on_float64(double /*value*/, code& /*ec*/) { return false; }

    static bool on_char(char /*value*/, code& /*ec*/) { return false; }

    bool on_string_part(std::string_view s, std::size_t /*size*/, code& /*ec*/) {
        text.append(s);
        return true;
    }

    bool on_string(std::string_view s, std::size_t /*size*/, code& ec) {
        text.append(s);
        if (target != nullptr) {
            *target = std::move(text);
            target = nullptr;
        } else if (depth == 2 && where == at::tags_key) {
            out->tags.emplace(std::move(map_key), std::move(text));
        } else {
            ec = ub::errc::type_mismatch;
            return false;
        }
        text.clear();
        return true;
    }

    bool on_key_part(std::string_view s, std::size_t /*size*/, code& /*ec*/) {
        key.append(s);
        return true;
    }

    bool on_key(std::string_view s, std::size_t /*size*/, code& ec) {
        key.append(s);
        if (depth == 1) {
            where = key == "files" ? at::files : at::tags_key;
        } else if (depth == 3) {
            if (key == "name") {
                target = &out->files.back().name;
            } else if (key == "length") {
                number = &out->files.back().size;
            } else {
                ec = ub::errc::unknown_field;
                return false;
            }
        } else {
            map_key = std::move(key);
        }
        key.clear();
        return true;
    }

    bool on_high_precision_part(std::string_view s, std::size_t /*size*/, code& /*ec*/) {
        text.append(s);
        return true;
    }

    bool on_high_precision(std::string_view s, std::size_t /*size*/, code& ec) {
        text.append(s);
        std::uint64_t v = 0;
        for (char const c : text) {
            if (c < '0' || c > '9' || v > (UINT64_MAX - 9) / 10) {
                ec = ub::errc::unsupported_value;
                return false;
            }
            v = (v * 10) + static_cast<unsigned>(c - '0');
        }
        text.clear();
        if (number == nullptr) {
            return false;
        }
        *number = v;
        number = nullptr;
        return true;
    }

    bool on_array_begin(ub::container_header h, code& /*ec*/) {
        ++depth;
        if (h.count) {
            out->files.reserve(
                static_cast<std::size_t>(std::min<std::uint64_t>(*h.count, 1U << 16U)));
        }
        return true;
    }

    bool on_array_end(std::size_t /*count*/, code& /*ec*/) {
        --depth;
        return true;
    }

    bool on_object_begin(ub::container_header /*header*/, code& /*ec*/) {
        ++depth;
        if (depth == 3) {
            out->files.emplace_back();
        }
        return true;
    }

    bool on_object_end(std::size_t /*count*/, code& /*ec*/) {
        --depth;
        return true;
    }
};

/** The records corpus written by a hand-written loop over the push encoder. */
template <class Sink>
void encode_direct(ub::encoder<Sink>& e, manifest const& m) {
    (void)e.begin_object({2, ub::marker::none});
    (void)e.key("files");
    (void)e.begin_array({m.files.size(), ub::marker::none});
    for (auto const& f : m.files) {
        (void)e.begin_object({2, ub::marker::none});
        (void)e.key("name");
        (void)e.string(f.name);
        (void)e.key("length");
        (void)e.integer(f.size);
        (void)e.end_object();
    }
    (void)e.end_array();
    (void)e.key("tags");
    (void)e.begin_object({m.tags.size(), ub::marker::none});
    for (auto const& [k, v] : m.tags) {
        (void)e.key(k);
        (void)e.string(v);
    }
    (void)e.end_object();
    (void)e.end_object();
}

std::size_t iterations_for(std::size_t bytes) {
    if (bytes > 100000) {
        return 4;
    }
    return bytes > 1000 ? 3U : 300U;
}

template <class F>
void report(char const* corpus, char const* op, std::size_t bytes, F&& f) {
    sample::workload const group{
        .name = corpus,
        .bytes = bytes,
        .iterations = iterations_for(bytes),
    };
    group.measure(op, f);
}

template <class T>
void typed_suite(char const* corpus, T const& value) {
    code ec;
    auto const bytes_result =
        webcpp::codecs::encode(ub::format(), value, webcpp::codecs::tokens::return_string);
    require(bytes_result.has_value(), "encode");
    auto const& bytes = *bytes_result;
    auto const in = ub::as_bytes(bytes);
    auto const n = bytes.size();

    // Verification before timing.
    {
        T back;
        ec = webcpp::codecs::decode_into(ub::format(), in, back).error();
        require(!ec && back == value, "decode_into");
        auto doc = ub::parse_view(in);
        require(doc.has_value(), "parse_view");
        T projected;
        ub::adapters::project(doc->root(), projected, ec);
        require(!ec && projected == value, "project");
    }
    sample::workload const group{.name = corpus, .bytes = n, .iterations = iterations_for(n)};
    group.conversions<ub::serializer>(ub::format(), in, value);
    auto const index = ub::parse_view(in);
    require(index.has_value(), "index");
    std::vector<ub::views::index_record> slots(index->record_count());
    group.measure("view_fixed", [&] {
        auto doc = ub::parse_view(in, slots);
        require(doc && doc->record_count() == slots.size(), "fixed view");
        sample::retain(*doc);
    });
    report(corpus, "events", n, [&] {
        ub::basic_parser<counter> p(ub::parse_options{});
        code e;
        p.write_some(false, in, e);
        require(!e && p.done(), "events");
        keep(p.handler().events);
    });
    report(corpus, "events_64", n, [&] {
        ub::basic_parser<counter> p(ub::parse_options{});
        code e;
        std::size_t used = 0;
        while (!p.done() && !e) {
            auto const k = std::min<std::size_t>(64, n - used);
            used += p.write_some(used + k < n, in.subspan(used, k), e);
        }
        require(!e, "events_64");
        keep(p.handler().events);
    });
    report(corpus, "cursor", n, [&] {
        code e;
        ub::cursor c(in, e);
        std::size_t events = 0;
        while (!c.done()) {
            ++events;
            c.next(e);
        }
        require(!e, "cursor");
        keep(events);
    });
    report(corpus, "view", n, [&] {
        auto doc = ub::parse_view(in);
        require(doc.has_value(), "view");
        sample::retain(*doc);
        keep(doc->record_count());
    });
    report(corpus, "parser_for_64", n, [&](bool verify) {
        T out;
        ub::parser_for<T> p(ub::parse_options(), &out);
        code e;
        std::size_t used = 0;
        while (!p.done() && !e) {
            auto const k = std::min<std::size_t>(64, n - used);
            used += p.write_some(used + k < n, in.subspan(used, k), e);
        }
        require(!e, "parser_for_64");
        if (verify) {
            require(used == n && out == value, "parser_for_64 result");
        }
        sample::retain(out);
    });
    report(corpus, "cursor_typed", n, [&](bool verify) {
        T out;
        code e;
        ub::cursor c(in, e);
        ub::adapters::typed_reader<T> reader(out);
        auto const status = webcpp::wire::drive(c, reader, e);
        require(!e, "cursor_typed");
        if (verify) {
            require(status == webcpp::wire::drive_status::stopped && c.done() && reader.done() &&
                        out == value,
                    "cursor_typed result");
        }
        sample::retain(out);
    });
    {
        auto doc = ub::parse_view(in);
        report(corpus, "project_only", n, [&] {
            T out;
            code e;
            ub::adapters::project(doc->root(), out, e);
            require(!e, "project_only");
            sample::retain(out);
        });
    }
    report(corpus, "view_and_project", n, [&] {
        auto doc = ub::parse_view(in);
        require(doc.has_value(), "view_and_project");
        T out;
        code e;
        ub::adapters::project(doc->root(), out, e);
        require(!e, "view_and_project");
        sample::retain(out);
    });
}

void native_loops(manifest const& m) {
    code ec;
    auto const bytes_result =
        webcpp::codecs::encode(ub::format(), m, webcpp::codecs::tokens::return_string);
    require(bytes_result.has_value(), "encode");
    auto const& bytes = *bytes_result;
    auto const in = ub::as_bytes(bytes);
    auto const n = bytes.size();
    {
        std::string direct;
        ub::encoder<ub::append_sink<std::string>> e{ub::append_sink<std::string>(direct)};
        encode_direct(e, m);
        require(e.done() && !e.error() && direct == bytes, "encode_direct");
        manifest out;
        ub::basic_parser<manifest_handler> p(ub::parse_options{});
        p.handler().out = &out;
        p.write_some(false, in, ec);
        require(!ec && out == m, "native handler");
    }
    report("records", "native_handler", n, [&] {
        manifest out;
        ub::basic_parser<manifest_handler> p(ub::parse_options{});
        p.handler().out = &out;
        code e;
        p.write_some(false, in, e);
        require(!e, "native_handler");
        sample::retain(out);
    });
    report("records", "encoder_direct", n, [&] {
        std::string out;
        ub::encoder<ub::append_sink<std::string>> e{ub::append_sink<std::string>(out)};
        encode_direct(e, m);
        require(e.done(), "encoder_direct");
        sample::retain(out);
    });
    report("records", "encoder_wire", n, [&](bool verify) {
        std::string out;
        ub::encoder<ub::append_sink<std::string>> e{ub::append_sink<std::string>(out)};
        webcpp::wire::output_traversal<manifest, ub::adapters::detail::wire_binding> t(m);
        ub::adapters::detail::wire_writer<decltype(e)> w{e};
        while (!t.done()) {
            require(static_cast<bool>(t(w)), "encoder_wire step");
        }
        if (verify) {
            require(e.done() && !e.error() && out == bytes, "encoder_wire result");
        }
        sample::retain(out);
    });
}

}  // namespace

// An escaping exception invalidates the run. Preserve the benchmark's process failure.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    if (!sample::begin<ub::basic_parser<counter>, ub::cursor, ub::views::index_record,
                       ub::serializer>(argc, argv)) {
        return 0;
    }
    auto const records = make_records();
    auto const binary = make_binary();
    auto const numbers = make_numbers();
    file_entry const small{.name = "demo", .size = 42};
    typed_suite("small", small);
    typed_suite("records", records);
    typed_suite("binary", binary);
    typed_suite("numbers", numbers);
    native_loops(records);
}
