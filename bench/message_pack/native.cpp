// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Native MessagePack measurements: parser events, cursor traversal, view
// indexing, typed decode_into, projection, the encoder, the pull serializer
// and round trips, on deterministic corpora. The corpus bytes come from an
// independent writer in this file; the library must reproduce them.
//
//   native --check   verify every operation once, without timing
//   native --run     print the raw batches for each corpus and operation

#include "../samples.hpp"

#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <webcpp/data_formats/message_pack.hpp>

#include <boost/describe.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mp = webcpp::data_formats::message_pack;
namespace wire = webcpp::wire;
using bytes = std::vector<std::byte>;
using code = boost::system::error_code;

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

namespace {

struct blob {
    std::string label;
    std::vector<std::byte> data;
    bool operator==(blob const&) const = default;
};
BOOST_DESCRIBE_STRUCT(blob, (), (label, data))

[[noreturn]] void fail(char const* what) {
    std::cerr << "check failed: " << what << '\n';
    std::exit(1);
}

void require(bool ok, char const* what) {
    if (!ok) {
        fail(what);
    }
}

/** splitmix64, seed recorded in the README. */
struct generator {
    std::uint64_t state;

    std::uint64_t next() {
        auto z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }
};

struct totals {
    std::size_t records{}, events{}, payload{}, extra_parts{};
};

/** The independent writer: minimal formats, map keys in the order given. */
struct writer {
    bytes out;
    totals expected;

    // One value per index slot. Only payloads acquire extra events across input splits.
    void body(std::size_t size) {
        ++expected.records;
        ++expected.events;
        expected.payload += size;
        if (size != 0) {
            expected.extra_parts += ((out.size() + size - 1) / 64) - (out.size() / 64);
        }
    }

    void byte(unsigned b) { out.push_back(static_cast<std::byte>(b)); }

    void be(std::uint64_t v, unsigned n) {
        for (unsigned i = n; i != 0; --i) {
            byte(static_cast<unsigned>((v >> (8U * (i - 1U))) & 0xffU));
        }
    }

    void uint(std::uint64_t v) {
        ++expected.records;
        ++expected.events;
        if (v < 128) {
            byte(static_cast<unsigned>(v));
        } else if (v <= 0xff) {
            byte(0xcc);
            be(v, 1);
        } else if (v <= 0xffff) {
            byte(0xcd);
            be(v, 2);
        } else if (v <= 0xffffffffULL) {
            byte(0xce);
            be(v, 4);
        } else {
            byte(0xcf);
            be(v, 8);
        }
    }

    void str(std::string_view s) {
        if (s.size() < 32) {
            byte(0xa0U | static_cast<unsigned>(s.size()));
        } else if (s.size() <= 0xff) {
            byte(0xd9);
            be(s.size(), 1);
        } else {
            byte(0xda);
            be(s.size(), 2);
        }
        body(s.size());
        for (char const c : s) {
            byte(static_cast<unsigned char>(c));
        }
    }

    void bin(bytes const& b) {
        byte(0xc6);
        be(b.size(), 4);
        body(b.size());
        out.insert(out.end(), b.begin(), b.end());
    }

    void header(unsigned fix, unsigned w16, std::size_t n) {
        ++expected.records;
        expected.events += 2;
        if (n < 16) {
            byte(fix | static_cast<unsigned>(n));
        } else {
            byte(w16);
            be(n, 2);
        }
    }

    void entry(file_entry const& f) {
        header(0x80, 0xde, 2);
        str("name");
        str(f.name);
        str("length");
        uint(f.size);
    }
};

struct corpus {
    char const* name;
    bytes wire{};
    manifest m{};
    blob b{};
    bool is_manifest{};
    totals expected{};
};

corpus small_corpus() {
    corpus c{.name = "small", .is_manifest = true};
    c.m.files = {{.name = "demo", .size = 42}};
    c.m.tags = {{"k", "v"}};
    writer w;
    w.header(0x80, 0xde, 2);
    w.str("files");
    w.header(0x90, 0xdc, 1);
    w.entry(c.m.files[0]);
    w.str("tags");
    w.header(0x80, 0xde, 1);
    w.str("k");
    w.str("v");
    c.expected = w.expected;
    c.wire = std::move(w.out);
    return c;
}

corpus records_corpus() {
    corpus c{.name = "records", .is_manifest = true};
    generator g{0x6d736770ULL};
    for (int i = 0; i < 1024; ++i) {
        auto const n = g.next();
        c.m.files.push_back(
            {.name = "dir/file-" + std::to_string(i) + ".bin", .size = n >> (n % 64)});
    }
    writer w;
    w.header(0x80, 0xde, 2);
    w.str("files");
    w.header(0x90, 0xdc, c.m.files.size());
    for (auto const& f : c.m.files) {
        w.entry(f);
    }
    w.str("tags");
    w.header(0x80, 0xde, 0);
    c.expected = w.expected;
    c.wire = std::move(w.out);
    return c;
}

corpus binary_corpus() {
    corpus c{.name = "binary", .is_manifest = false};
    c.b.label = "payload";
    c.b.data.resize(262144);
    for (std::size_t i = 0; i < c.b.data.size(); ++i) {
        c.b.data[i] = static_cast<std::byte>(i);
    }
    writer w;
    w.header(0x80, 0xde, 2);
    w.str("label");
    w.str(c.b.label);
    w.str("data");
    w.bin(c.b.data);
    c.expected = w.expected;
    c.wire = std::move(w.out);
    return c;
}

/** Counts events and payload bytes, no conversion. */
struct counter {
    std::size_t events{};
    std::size_t payload{};

    bool on_event(mp::event const& e, code& /*ec*/) {
        ++events;
        payload += e.data.size();
        return true;
    }
};

template <class T>
T const& value_of(corpus const& c) {
    if constexpr (std::same_as<T, manifest>) {
        return c.m;
    } else {
        return c.b;
    }
}

/** The native direct loop reads a manifest from cursor events without Wire. */
struct manifest_reader {
    mp::cursor& cur;
    code ec{};

    bool next() {
        cur.next(ec);
        return !ec && !cur.done();
    }

    bool text(std::string& s) const {
        auto const& e = cur.current();
        if (e.kind != mp::event_kind::str) {
            return false;
        }
        s.assign(mp::as_text(e.data));
        return true;
    }

    bool entry(file_entry& f, std::string& key) {
        if (cur.current().kind != mp::event_kind::begin_map || !next()) {
            return false;
        }
        while (cur.current().kind != mp::event_kind::end_map) {
            if (!text(key) || !next()) {
                return false;
            }
            if (key == "name") {
                if (!text(f.name)) {
                    return false;
                }
            } else if (key == "length") {
                auto const v = cur.current().to_integer<std::uint64_t>();
                if (!v) {
                    return false;
                }
                f.size = *v;
            } else {
                return false;
            }
            if (!next()) {
                return false;
            }
        }
        return true;
    }

    bool files(manifest& out, std::string& key) {
        if (cur.current().kind != mp::event_kind::begin_array || !next()) {
            return false;
        }
        while (cur.current().kind != mp::event_kind::end_array) {
            file_entry f;
            if (!entry(f, key)) {
                return false;
            }
            out.files.push_back(std::move(f));
            if (!next()) {
                return false;
            }
        }
        return true;
    }

    bool tags(manifest& out, std::string& key) {
        if (cur.current().kind != mp::event_kind::begin_map || !next()) {
            return false;
        }
        std::string value;
        while (cur.current().kind != mp::event_kind::end_map) {
            if (!text(key) || !next() || !text(value) || !next()) {
                return false;
            }
            out.tags.emplace(key, value);
        }
        return true;
    }

    bool read(manifest& out) {
        if (cur.done() || cur.current().kind != mp::event_kind::begin_map || !next()) {
            return false;
        }
        std::string key;
        while (cur.current().kind != mp::event_kind::end_map) {
            if (!text(key) || !next()) {
                return false;
            }
            if (key == "files") {
                if (!files(out, key)) {
                    return false;
                }
            } else if (key == "tags") {
                if (!tags(out, key)) {
                    return false;
                }
            } else {
                return false;
            }
            if (!next()) {
                return false;
            }
        }
        // Only the step past the closing event checks for trailing data.
        cur.next(ec);
        return !ec && cur.done();
    }
};

std::size_t iterations_for(std::size_t bytes_count) {
    if (bytes_count > 100000) {
        return 4;
    }
    return bytes_count > 1000 ? 3U : 300U;
}

void measure_events(sample::workload const& group, corpus const& c, mp::byte_view const& input,
                    std::size_t& sink_value) {
    group.measure("parser_events", [&](bool verify) {
        mp::basic_parser<counter> p(mp::parse_options{});
        code ec;
        auto const n = p.write_some(false, input, ec);
        if (verify) {
            require(!ec && n == input.size() && p.done() &&
                        p.handler().events == c.expected.events &&
                        p.handler().payload == c.expected.payload,
                    "parser");
        }
        sink_value += p.handler().events;
    });
    group.measure("parser_events_64", [&](bool verify) {
        mp::basic_parser<counter> p(mp::parse_options{});
        code ec;
        std::size_t at = 0;
        while (!p.done() && !ec) {
            auto const n = (std::min<std::size_t>)(64, input.size() - at);
            auto const used = p.write_some(at + n < input.size(), input.subspan(at, n), ec);
            if (verify) {
                require(n != 0 && used == n, "parser progress");
            }
            at += used;
        }
        if (verify) {
            require(!ec && at == input.size() && p.done() &&
                        p.handler().events == c.expected.events + c.expected.extra_parts &&
                        p.handler().payload == c.expected.payload,
                    "parser 64");
        }
        sink_value += p.handler().events;
    });
    group.measure("cursor", [&](bool verify) {
        mp::cursor cur(input);
        code ec;
        std::size_t n = 0;
        for (; !cur.done(); cur.next(ec)) {
            ++n;
        }
        if (verify) {
            require(!ec && !cur.error() && n == c.expected.events, "cursor");
        }
        sink_value += n;
    });
}

template <class T>
void measure_encoders(sample::workload const& group, corpus const& c, T const& value,
                      std::size_t& sink_value) {
    bytes out;
    out.reserve(c.wire.size());
    group.measure("encoder", [&](bool verify) {
        out.clear();
        mp::encoder w(mp::append_sink<bytes>(out), mp::encode_options{});
        if constexpr (std::same_as<T, manifest>) {
            w.begin_map(2);
            w.str("files");
            w.begin_array(value.files.size());
            for (auto const& f : value.files) {
                w.begin_map(2);
                w.str("name");
                w.str(f.name);
                w.str("length");
                w.integer(f.size);
                w.end_map();
            }
            w.end_array();
            w.str("tags");
            w.begin_map(value.tags.size());
            for (auto const& [k, v] : value.tags) {
                w.str(k);
                w.str(v);
            }
            w.end_map();
            w.end_map();
        } else {
            w.begin_map(2);
            w.str("label");
            w.str(value.label);
            w.str("data");
            w.bin(value.data);
            w.end_map();
        }
        require(w.finish() && (!verify || out == c.wire), "encoder");
        sample::observe(out);
        sink_value += out.size();
    });
    group.measure("adapters_write", [&](bool verify) {
        out.clear();
        mp::encoder w(mp::append_sink<bytes>(out), mp::encode_options{});
        auto const ok = mp::adapters::write(w, value).has_value();
        if (verify) {
            require(ok && out == c.wire, "write");
        }
        sample::observe(out);
        sink_value += out.size();
    });
}

/** Every operation takes `verify`: true once to check its result, false when timed. */
template <class T>
void run(corpus const& c, std::size_t& sink_value) {
    auto const& value = value_of<T>(c);
    auto const input = mp::byte_view(c.wire);
    sample::workload const group{
        .name = c.name,
        .bytes = c.wire.size(),
        .iterations = iterations_for(c.wire.size()),
    };
    group.conversions<mp::serializer>(mp::formats::message_pack, input, value);

    measure_events(group, c, input, sink_value);
    auto const check_index = [&](auto const& doc, bool verify) {
        require(doc.has_value(), "view");
        if (verify) {
            require(doc->record_count() == c.expected.records &&
                        std::ranges::equal(doc->root().encoded_bytes(), input),
                    "index extent");
            T out{};
            code ec;
            mp::adapters::project(doc->root(), out, ec);
            require(!ec && out == value, "index values");
        }
        sample::retain(*doc);
        sink_value += doc->record_count();
    };
    group.measure("view", [&](bool verify) {
        auto const doc = mp::parse_view(input);
        check_index(doc, verify);
    });
    std::vector<mp::views::index_record> slots(c.wire.size());
    group.measure("view_fixed", [&](bool verify) {
        auto const doc = mp::parse_view(input, slots);
        check_index(doc, verify);
    });
    if constexpr (std::same_as<T, manifest>) {
        group.measure("cursor_by_hand", [&](bool verify) {
            manifest out{};
            mp::cursor cur(input);
            bool const ok = manifest_reader{.cur = cur}.read(out);
            if (verify) {
                require(ok && out == value, "by hand");
            }
            sample::retain(out);
            sink_value += out.files.size();
        });
    }
    auto const index = mp::parse_view(input);
    require(index.has_value(), "index");
    group.measure("project_only", [&](bool verify) {
        T out{};
        code ec;
        mp::adapters::project(index->root(), out, ec);
        require(!ec && (!verify || out == value), "project existing index");
        sample::retain(out);
    });
    group.measure("wire_drive", [&](bool verify) {
        T out{};
        mp::cursor cur(input);
        mp::adapters::typed_reader<T> reader(out);
        code ec;
        auto const status = wire::drive(cur, reader, ec);
        if (verify) {
            require(!ec && status == wire::drive_status::stopped && cur.done() && reader.done() &&
                        out == value,
                    "wire drive");
        }
        sample::retain(out);
        sink_value += ec ? 0 : 1;
    });
    group.measure("view_project", [&](bool verify) {
        auto const doc = mp::parse_view(input);
        require(doc.has_value(), "projection input");
        T out{};
        code ec;
        mp::adapters::project(doc->root(), out, ec);
        if (verify) {
            require(!ec && out == value, "project");
        }
        sample::retain(out);
        sink_value += ec ? 0 : 1;
    });
    measure_encoders(group, c, value, sink_value);
}

}  // namespace

// An escaping exception invalidates the run. Preserve the benchmark's process failure.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    if (!sample::begin<mp::basic_parser<counter>, mp::cursor, mp::views::index_record,
                       mp::serializer>(argc, argv)) {
        return 0;
    }
    static std::size_t sink_value{};
    run<manifest>(small_corpus(), sink_value);
    run<manifest>(records_corpus(), sink_value);
    run<blob>(binary_corpus(), sink_value);
    return sink_value == 0 ? 1 : 0;
}
