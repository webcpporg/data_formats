// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include "../samples.hpp"

#include <webcpp/data_formats/bencode/adapters.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>
#include <webcpp/data_formats/bencode/encoder.hpp>
#include <webcpp/data_formats/bencode/sink.hpp>
#include <webcpp/data_formats/bencode/views.hpp>
#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>
#ifdef BENCH_LIBTORRENT
#include <libtorrent/bdecode.hpp>
#endif
#include <boost/container/vector.hpp>

#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

namespace be = webcpp::data_formats::bencode;
namespace codecs = webcpp::codecs;
namespace wire = webcpp::wire;
using code = boost::system::error_code;
using sample::observe;
using sample::require;

namespace {

struct record {
    std::string payload;
    std::uint64_t id{};
    bool operator==(record const&) const = default;
};
BOOST_DESCRIBE_STRUCT(record, (), (payload, id))
using records = boost::container::vector<record>;

// Independent fixture encoder. No production parsing or serialization here.
std::string wire_for(record const& r) {
    return "d2:idi" + std::to_string(r.id) + "e7:payload" + std::to_string(r.payload.size()) + ":" +
           r.payload + "e";
}

struct counter {
    // The WASI size limit macro can have a different unsigned type from size_t.
    static constexpr std::size_t max_array_size = SIZE_MAX;
    static constexpr auto max_dictionary_size = max_array_size;
    static constexpr auto max_integer_digits = max_array_size;
    static constexpr auto max_bytes_size = max_array_size;
    static constexpr auto max_key_size = max_array_size;
    std::size_t tokens{}, payload{}, documents{};

    static bool on_document_begin(code& /*ec*/) { return true; }

    bool on_document_end(code& /*ec*/) {
        ++documents;
        return true;
    }

    bool on_array_begin(code& /*ec*/) {
        ++tokens;
        return true;
    }

    static bool on_array_end(std::size_t /*size*/, code& /*ec*/) { return true; }

    bool on_dictionary_begin(code& /*ec*/) {
        ++tokens;
        return true;
    }

    static bool on_dictionary_end(std::size_t /*size*/, code& /*ec*/) { return true; }

    static bool on_key_part(be::byte_view /*part*/, std::size_t /*size*/, code& /*ec*/) {
        return true;
    }

    bool on_key(be::byte_view /*part*/, std::size_t /*size*/, code& /*ec*/) {
        ++tokens;
        return true;
    }

    bool on_bytes_part(be::byte_view b, std::size_t /*size*/, code& /*ec*/) {
        payload += b.size();
        return true;
    }

    bool on_bytes(be::byte_view b, std::size_t /*size*/, code& /*ec*/) {
        payload += b.size();
        ++tokens;
        return true;
    }

    static bool on_integer_part(std::string_view /*text*/, std::size_t /*size*/, code& /*ec*/) {
        return true;
    }

    bool on_big_integer(std::string_view /*text*/, std::size_t /*size*/, code& /*ec*/) {
        ++tokens;
        return true;
    }

    bool on_int64(std::int64_t /*value*/, std::string_view /*text*/, std::size_t /*size*/,
                  code& /*ec*/) {
        ++tokens;
        return true;
    }

    bool on_uint64(std::uint64_t /*value*/, std::string_view /*text*/, std::size_t /*size*/,
                   code& /*ec*/) {
        ++tokens;
        return true;
    }
};

template <class Parser>
void feed(Parser& parser, std::string_view input, std::size_t chunk) {
    code ec;
    while (!input.empty()) {
        auto const n = (std::min)(chunk, input.size());
        auto const consumed = parser.write_some(n != input.size(), input.data(), n, ec);
        require(!ec && consumed == n, "write_some");
        input.remove_prefix(n);
    }
    require(parser.done(), "end of input");
}

template <class T>
void measure_views(sample::workload const& f, std::string const& encoded, T const& expected,
                   be::byte_view const& bytes, std::size_t tokens,
                   std::vector<be::views::index_record>& slots) {
    auto check_index = [&](auto const& doc, bool verify) {
        require(doc && doc->token_count() == tokens, "index");
        if (verify) {
            require(be::as_text(doc->root().encoded_bytes()) == encoded, "original bytes");
            T value{};
            code ec;
            be::adapters::project(doc->root(), value, ec);
            require(!ec && value == expected, "indexed values");
        }
        sample::retain(*doc);
    };
    f.measure("view", [&](bool verify) { check_index(be::views::parse_view(bytes), verify); });
    be::parse_options estimated;
    estimated.initial_index_capacity = tokens;
    f.measure("view_estimated",
              [&](bool verify) { check_index(be::views::parse_view(bytes, estimated), verify); });
    f.measure("view_fixed",
              [&](bool verify) { check_index(be::views::parse_view(bytes, slots), verify); });
#ifdef BENCH_LIBTORRENT
    f.measure("lt_view", [&](bool verify) {
        libtorrent::error_code ec;
        auto root = libtorrent::bdecode({encoded.data(), std::ssize(encoded)}, ec);
        require(!ec && root.data_section().size() == std::ssize(encoded), "lt_view");
        if (verify) {
            auto data = root.data_section();
            require(data.data() == encoded.data() &&
                        std::string_view(data.data(), encoded.size()) == encoded,
                    "lt source");
        }
        sample::retain(root);
    });
#endif
    if constexpr (std::same_as<T, record>) {
        auto selected = std::to_string(expected.payload.size()) + ":" + expected.payload;
        f.measure("find_view", [&](bool verify) {
            auto field = be::views::find_view(bytes, "payload");
            require(field && field->encoded_bytes().size() == selected.size(), "find_view");
            if (verify) {
                require(be::as_text(field->encoded_bytes()) == selected, "selected bytes");
            }
            observe(*field);
        });
        f.measure("view_and_find", [&](bool verify) {
            auto root = be::views::parse_view(bytes);
            require(root.has_value(), "view_and_find");
            auto field = root->root().at("payload");
            require(field && field->encoded_size() == selected.size(), "indexed field");
            if (verify) {
                require(be::as_text(field->encoded_bytes()) == selected, "indexed bytes");
            }
            observe(*field);
        });
    }
}

void measure_events(sample::workload const& f, std::string const& encoded, std::size_t tokens,
                    be::byte_view const& bytes, std::size_t payload_bytes) {
    for (auto const chunk : {bytes.size(), std::size_t{64}}) {
        bool const whole = chunk == bytes.size();
        f.measure(whole ? "events" : "events_64", [&](bool /*verify*/) {
            be::basic_parser<counter> p(be::parse_options{});
            feed(p, encoded, chunk);
            auto const& h = p.handler();
            require(h.tokens == tokens && h.payload == payload_bytes && h.documents == 1, "events");
            observe(h);
        });
    }
    f.measure("cursor", [&](bool /*verify*/) {
        code ec;
        be::cursor c(bytes);
        std::size_t seen = 0;
        std::size_t payload = 0;
        for (; !c.done(); c.next(ec)) {
            auto const& e = c.current();
            switch (e.type) {
                case be::event_kind::bytes_part: payload += e.data.size(); break;
                case be::event_kind::key:
                case be::event_kind::integer_end:
                case be::event_kind::bytes_end:
                case be::event_kind::array_begin:
                case be::event_kind::dictionary_begin: ++seen; break;
                default: break;
            }
        }
        require(!ec && seen == tokens && payload == payload_bytes, "cursor");
        observe(seen);
    });
}

template <class T>
void run(std::string_view name, std::string const& encoded, std::size_t iterations,
         T const& expected, std::size_t payload_bytes) {
    sample::workload const f{.name = name, .bytes = encoded.size(), .iterations = iterations};
    auto const bytes = be::as_bytes(encoded);

    auto index = be::views::parse_view(bytes);
    require(index && index->root().encoded_size() == bytes.size(), "fixture");
    // Each dictionary contributes its own entry, two keys and two values.
    auto const tokens = [&] {
        if constexpr (std::same_as<T, record>) {
            return std::size_t{5};
        } else {
            return 1 + (5 * expected.size());
        }
    }();
    require(index->token_count() == tokens, "fixture tokens");
    std::vector<be::views::index_record> slots(tokens);
    measure_views(f, encoded, expected, bytes, tokens, slots);
    measure_events(f, encoded, tokens, bytes, payload_bytes);
    auto check_typed = [&](T const& value, bool verify) {
        if (verify) {
            require(value == expected, "typed result");
        }
        sample::retain(value);
    };
    f.conversions<be::serializer>(be::format(), std::string_view(encoded), expected);
    f.measure("cursor_typed", [&](bool verify) {
        code ec;
        T value{};
        be::cursor native(bytes);
        be::adapters::wire_cursor events(native, ec);
        wire::typed_reader<T, be::adapters::wire_binding> reader(value);
        auto const status = wire::drive(events, reader, ec);
        require(!ec && status == wire::drive_status::stopped && events.done() && reader.done(),
                "cursor_typed");
        check_typed(value, verify);
    });
    f.measure("parser_for_64", [&](bool verify) {
        T value{};
        be::parser_for<T> p({}, &value);
        feed(p, encoded, 64);
        check_typed(value, verify);
    });
    auto project = [&](auto const& doc, bool verify) {
        code ec;
        T value{};
        require(doc.has_value(), "project index");
        be::adapters::project(doc->root(), value, ec);
        require(!ec, "project");
        check_typed(value, verify);
    };
    f.measure("project_only", [&](bool verify) { project(index, verify); });
    f.measure("view_and_project",
              [&](bool verify) { project(be::views::parse_view(bytes), verify); });
    f.measure("encode_string", [&](bool verify) {
        auto const result = codecs::encode(be::format(), expected, codecs::tokens::return_string);
        require(result && (!verify || *result == encoded), "encode string");
        sample::retain(*result);
    });
    std::vector<std::byte> storage(encoded.size());
    f.measure("encoder_direct", [&](bool verify) {
        be::span_sink sink{storage};
        be::encoder<be::span_sink> out(sink);
        auto const write = [&](record const& r) {
            require(out.begin_object() && out.key("id") && out.integer(r.id) &&
                        out.key("payload") && out.bytes(be::as_bytes(r.payload)) &&
                        out.end_object(),
                    "record");
        };
        if constexpr (std::same_as<T, record>) {
            write(expected);
        } else {
            require(out.begin_array().has_value(), "array");
            for (auto const& r : expected) {
                write(r);
            }
            require(out.end_array().has_value(), "array end");
        }
        require(out.finish() && sink.bytes_written() == bytes.size() &&
                    (!verify || std::ranges::equal(storage, bytes)),
                "encoder");
        observe(storage);
    });
}

}  // namespace

// An escaping exception invalidates the run. Preserve the benchmark's process failure.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    if (!sample::begin<be::basic_parser<counter>, be::cursor, be::views::index_record,
                       be::serializer>(argc, argv)) {
        return 0;
    }
    record const first{.payload = std::string("A\0\xff", 3), .id = 42};
    run("small", wire_for(first), 300, first, first.payload.size());
    record binary{.payload = std::string(262140, ' '), .id = 2147483648ULL};
    for (std::size_t i = 0; i != binary.payload.size(); ++i) {
        binary.payload[i] = static_cast<char>(i & 255U);
    }
    run("binary", wire_for(binary), 4, binary, binary.payload.size());
    records batch;
    std::string wire = "l";
    std::size_t total = 0;
    for (std::size_t i = 0; i != 1024; ++i) {
        batch.push_back(record{.payload = "record-payload-" + std::to_string(i), .id = i});
        wire += wire_for(batch.back());
        total += batch.back().payload.size();
    }
    run("records", wire + "e", 3, batch, total);
}
