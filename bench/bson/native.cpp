// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Native BSON benchmark: every reader and writer of the library over three
// deterministic inputs, plus the native direct loops next to the shared Wire
// paths. Not a test; build it in release mode (see README.md). `--check`
// verifies every result once without timing.

#include "../manifest.hpp"
#include "../samples.hpp"

#include <webcpp/data_formats/bson.hpp>
#include <webcpp/data_formats/bson/codecs.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using code = boost::system::error_code;

namespace {

[[noreturn]] void fail(char const* what) {
    std::cerr << "check failed: " << what << '\n';
    std::exit(1);
}

void require(bool ok, char const* what) {
    if (!ok) {
        fail(what);
    }
}

/** Opaque use of a value, so the optimizer keeps the work. */
void keep(std::uint64_t v) {
    static volatile std::uint64_t sink_value = 0;
    sink_value = sink_value + v;
}

// Native consumers ---------------------------------------------------------------

/** Counts events and payload bytes from named callbacks. */
struct counter {
    std::uint64_t events{};
    std::uint64_t bytes{};

    bool hit() {
        ++events;
        return true;
    }

    bool on_document_begin(std::size_t /*size*/, code& /*ec*/) { return hit(); }

    bool on_document_end(std::size_t /*size*/, code& /*ec*/) { return hit(); }

    bool on_array_begin(std::size_t /*size*/, code& /*ec*/) { return hit(); }

    bool on_array_end(std::size_t /*size*/, code& /*ec*/) { return hit(); }

    bool on_key_part(std::string_view s, code& /*ec*/) { return bytes += s.size(), true; }

    bool on_key(std::string_view s, code& /*ec*/) { return bytes += s.size(), hit(); }

    bool on_double(double /*value*/, code& /*ec*/) { return hit(); }

    bool on_int32(std::int32_t /*value*/, code& /*ec*/) { return hit(); }

    bool on_int64(std::int64_t v, code& /*ec*/) {
        bytes += static_cast<std::uint64_t>(v) & 1U;
        return hit();
    }

    bool on_bool(bool /*value*/, code& /*ec*/) { return hit(); }

    bool on_null(code& /*ec*/) { return hit(); }

    bool on_undefined(code& /*ec*/) { return hit(); }

    bool on_min_key(code& /*ec*/) { return hit(); }

    bool on_max_key(code& /*ec*/) { return hit(); }

    bool on_datetime(std::int64_t /*value*/, code& /*ec*/) { return hit(); }

    bool on_timestamp(bson::timestamp /*value*/, code& /*ec*/) { return hit(); }

    bool on_object_id(bson::object_id const& /*id*/, code& /*ec*/) { return hit(); }

    bool on_decimal128(bson::decimal128 const& /*value*/, code& /*ec*/) { return hit(); }

    bool on_string_part(std::string_view s, code& /*ec*/) { return bytes += s.size(), true; }

    bool on_string(std::string_view s, code& /*ec*/) { return bytes += s.size(), hit(); }

    static bool on_javascript_part(std::string_view /*text*/, code& /*ec*/) { return true; }

    bool on_javascript(std::string_view /*text*/, code& /*ec*/) { return hit(); }

    static bool on_symbol_part(std::string_view /*text*/, code& /*ec*/) { return true; }

    bool on_symbol(std::string_view /*text*/, code& /*ec*/) { return hit(); }

    bool on_binary_part(bson::byte_view b, std::uint8_t /*subtype*/, code& /*ec*/) {
        return bytes += b.size(), true;
    }

    bool on_binary(bson::byte_view b, std::uint8_t /*subtype*/, code& /*ec*/) {
        return bytes += b.size(), hit();
    }

    static bool on_regex_pattern_part(std::string_view /*text*/, code& /*ec*/) { return true; }

    static bool on_regex_pattern(std::string_view /*text*/, code& /*ec*/) { return true; }

    static bool on_regex_options_part(std::string_view /*text*/, code& /*ec*/) { return true; }

    bool on_regex_options(std::string_view /*text*/, code& /*ec*/) { return hit(); }

    static bool on_db_pointer_namespace_part(std::string_view /*text*/, code& /*ec*/) {
        return true;
    }

    static bool on_db_pointer_namespace(std::string_view /*text*/, code& /*ec*/) { return true; }

    bool on_db_pointer_id(bson::object_id const& /*id*/, code& /*ec*/) { return hit(); }

    bool on_code_with_scope_begin(std::size_t /*size*/, code& /*ec*/) { return hit(); }

    bool on_code_with_scope_end(code& /*ec*/) { return hit(); }
};

std::uint64_t parser_events(bson::byte_view in, std::size_t chunk) {
    bson::basic_parser<counter> p({});
    code ec;
    std::size_t at = 0;
    while (!p.done()) {
        auto const n = std::min(chunk, in.size() - at);
        at += p.write_some(at + n != in.size(), in.subspan(at, n), ec);
        require(!ec, "parser");
    }
    return p.handler().events + p.handler().bytes;
}

std::uint64_t cursor_events(bson::byte_view in) {
    code ec;
    bson::cursor c(in, ec);
    std::uint64_t n = 0;
    while (!c.done()) {
        n += c.current().data.size() + 1;
        c.next(ec);
    }
    require(!ec, "cursor");
    return n;
}

struct wire_counter {
    std::uint64_t n{};

    wire::flow operator()(wire::event const& e, code& /*ec*/) {
        n += e.data.size() + 1;
        return wire::flow::next;
    }
};

std::uint64_t wire_cursor_events(bson::byte_view in) {
    code ec;
    bson::wire_cursor c(in, ec);
    wire_counter v;
    wire::drive(c, v, ec);
    require(!ec, "wire cursor");
    return v.n;
}

std::uint64_t view_index(bson::byte_view in, std::pmr::memory_resource* r) {
    auto doc = bson::parse_view(in, bson::parse_options(), r);
    require(doc.has_value(), "view");
    sample::retain(*doc);
    return doc->record_count();
}

/** The native direct loop: decode a manifest from the native cursor by hand. */
model::manifest manual_manifest(bson::byte_view in) {
    code ec;
    bson::cursor c(in, ec);
    model::manifest m;
    enum class where { root, files, entry, tags } at = where::root;
    std::string key;
    model::file_entry current;
    while (!c.done()) {
        auto const& e = c.current();
        switch (e.kind) {
            case bson::event_kind::key: key.assign(e.text()); break;
            case bson::event_kind::array_begin: at = where::files; break;
            case bson::event_kind::array_end: at = where::root; break;
            case bson::event_kind::document_begin:
                if (at == where::files) {
                    at = where::entry;
                } else if (at == where::root && key == "tags") {
                    at = where::tags;
                }
                break;
            case bson::event_kind::document_end:
                if (at == where::entry) {
                    m.files.push_back(std::move(current));
                    current = {};
                    at = where::files;
                } else if (at == where::tags) {
                    at = where::root;
                }
                break;
            case bson::event_kind::text:
                if (at == where::entry) {
                    current.name.assign(e.text());
                } else if (at == where::tags) {
                    m.tags.emplace(key, e.text());
                }
                break;
            case bson::event_kind::scalar:
                current.size = static_cast<std::uint64_t>(e.int64());
                break;
            default: break;
        }
        c.next(ec);
    }
    require(!ec, "manual manifest");
    return m;
}

/** The native direct loop over a view: navigate and copy by hand. */
model::manifest manual_projection(bson::views::value_view root) {
    model::manifest m;
    for (auto const item : *root.at("files")->as_array()) {
        auto const entry = *item.as_document();
        m.files.push_back({
            .name = std::string(*entry.at("name")->as_string()),
            .size = *entry.at("length")->to_integer<std::uint64_t>(),
        });
    }
    for (auto [k, v] : *root.at("tags")->as_document()) {
        m.tags.emplace(std::string(k), std::string(*v.as_string()));
    }
    return m;
}

template <class T>
std::vector<std::byte> push_encode(T const& value) {
    std::vector<std::byte> out;
    bson::append_sink<std::vector<std::byte>> sink(out);
    bson::encoder<bson::append_sink<std::vector<std::byte>>> e(sink);
    require(bson::adapters::write(e, value).has_value(), "push encoder");
    return out;
}

template <class T>
std::size_t push_encode_span(T const& value, std::vector<std::byte>& storage) {
    bson::span_sink sink(storage);
    bson::encoder<bson::span_sink> e(sink);
    require(bson::adapters::write(e, value).has_value(), "push encoder into a span");
    return sink.position();
}

/** A cheap witness of a decoded value, so the optimizer keeps the decoding. */
std::uint64_t witness(model::file_entry const& v) {
    return v.size + v.name.size();
}

std::uint64_t witness(model::manifest const& v) {
    return v.files.size() + v.tags.size() + v.files.back().size;
}

std::uint64_t witness(model::blob const& v) {
    return v.data.size() + static_cast<std::uint64_t>(v.data.back());
}

template <class T>
void measure(char const* name, T const& value, std::size_t repeat) {
    code ec;
    auto const bytes_result = webcpp::codecs::encode(bson::format(), value);
    require(bytes_result.has_value(), "encode");
    auto const& bytes = std::as_bytes(std::span(*bytes_result));
    bson::byte_view const in(bytes);
    require(std::ranges::equal(push_encode(value), bytes), "push equals pull");
    {
        T a;
        ec = webcpp::codecs::decode_into(bson::format(), in, a).error();
        require(!ec && a == value, "decode_into result");
        auto doc = bson::parse_view(in);
        T b;
        bson::adapters::project(doc->root(), b, ec);
        require(!ec && b == value, "project result");
    }

    std::vector<std::byte> storage(bytes.size());
    std::vector<bson::views::index_record> records((bytes.size() / 2) + 1);
    std::array<std::byte, 1U << 16U> arena{};

    sample::workload const group{.name = name, .bytes = bytes.size(), .iterations = repeat};
    group.conversions<bson::serializer>(bson::format(), in, value);
    auto const add = [&](char const* op, auto&& f) { group.measure(op, f); };
    add("parser_events", [&] { keep(parser_events(in, in.size())); });
    add("parser_events_64", [&] { keep(parser_events(in, 64)); });
    add("cursor", [&] { keep(cursor_events(in)); });
    add("wire_cursor_drive", [&] { keep(wire_cursor_events(in)); });
    add("view_index", [&] { keep(view_index(in, std::pmr::get_default_resource())); });
    add("view_index_arena", [&] {
        std::pmr::monotonic_buffer_resource r(arena.data(), arena.size());
        keep(view_index(in, &r));
    });
    add("view_index_fixed", [&] {
        auto doc = bson::parse_view(in, records);
        require(doc.has_value(), "fixed view");
        keep(doc->record_count());
    });
    auto const reusable = bson::parse_view(in);
    require(reusable.has_value(), "reusable index");
    add("project_only", [&](bool verify) {
        T out;
        bson::adapters::project(reusable->root(), out, ec);
        require(!ec && (!verify || out == value), "reused projection");
        sample::retain(out);
    });
    add("view_project", [&] {
        auto doc = bson::parse_view(in);
        require(doc.has_value(), "view for projection");
        T out;
        bson::adapters::project(doc->root(), out, ec);
        require(!ec, "project");
        sample::retain(out);
        keep(witness(out));
    });
    add("push_encoder_vector", [&] {
        auto const output = push_encode(value);
        sample::retain(output);
    });
    add("push_encoder_span", [&](bool verify) {
        auto const n = push_encode_span(value, storage);
        if (verify) {
            require(n == bytes.size() && std::ranges::equal(storage, bytes),
                    "push_encoder_span result");
        }
        keep(n);
    });
    if constexpr (std::same_as<T, model::manifest>) {
        require(manual_manifest(in) == value, "manual manifest");
        add("manual_cursor_loop", [&] { sample::retain(manual_manifest(in)); });
        add("manual_view_loop", [&](bool verify) {
            auto doc = bson::parse_view(in);
            if (verify) {
                require(doc.has_value(), "manual_view_loop index");
            }
            auto const out = manual_projection(doc->root());
            if (verify) {
                require(out == value, "manual_view_loop result");
            }
            sample::retain(out);
        });
    }
}

}  // namespace

// An escaping exception invalidates the run. Preserve the benchmark's process failure.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    if (!sample::begin<bson::basic_parser<counter>, bson::cursor, bson::views::index_record,
                       bson::serializer>(argc, argv)) {
        return 0;
    }
    measure("small", small_value(), 300);
    measure("records", records_value(), 3);
    measure("binary", binary_value(), 4);
}
