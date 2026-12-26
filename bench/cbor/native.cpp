// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include "../manifest.hpp"
#include "../samples.hpp"

#include <webcpp/data_formats/cbor.hpp>
#include <webcpp/data_formats/cbor/adapters/handler.hpp>
#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
#include <webcpp/wire/cursor.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace {
namespace cbor = webcpp::data_formats::cbor;
namespace wire = webcpp::wire;
using sample::require;
using code = boost::system::error_code;

struct counter {
    std::size_t& seen;

    cbor::result<cbor::event_action> operator()(cbor::event_view const& event) const {
        seen += 1 + static_cast<std::size_t>(event.type());
        return cbor::event_action::proceed;
    }
};

auto parser_for(std::size_t& seen) {
    return cbor::basic_parser(cbor::adapters::event_handler(counter{seen}));
}

std::size_t events(cbor::bytes_view rest, std::size_t chunk) {
    std::size_t seen = 0;
    auto parser = parser_for(seen);
    while (!rest.empty()) {
        auto const n = (std::min)(rest.size(), chunk);
        auto const r = parser.write_some(rest.first(n));
        require(r && r->consumed == n, "parser");
        rest = rest.subspan(n);
    }
    require(parser.finish().has_value(), "finish");
    return seen;
}

// Hand-written encoder for the same declaration order as the general profile.
void direct(cbor::bytes_encoder& e, model::manifest const& m) {
    require(e.begin_map(2) && e.text("files") && e.begin_array(m.files.size()), "manifest");
    for (auto const& file : m.files) {
        require(e.begin_map(2) && e.text("name") && e.text(file.name) && e.text("length") &&
                    e.unsigned_integer(file.size) && e.end_map(),
                "file");
    }
    require(e.end_array() && e.text("tags") && e.begin_map(m.tags.size()), "tags");
    for (auto const& [key, value] : m.tags) {
        require(e.text(key) && e.text(value), "tag");
    }
    require(e.end_map() && e.end_map(), "manifest end");
}

// Reconstruct the counters from the model before the parser workloads. The
// fixtures have definite containers, preferred heads and nonempty strings.
struct totals {
    using kind = cbor::event_kind;
    std::size_t bytes{}, events{}, extra{}, wire_count{};

    static std::size_t weight(kind event) { return 1 + static_cast<std::size_t>(event); }

    static std::size_t head(std::uint64_t n) {
        if (n < 24) {
            return 1;
        }
        if (n <= 0xff) {
            return 2;
        }
        if (n <= 0xffff) {
            return 3;
        }
        return n <= 0xffffffff ? 5 : 9;
    }

    void container(std::size_t count, kind begin, kind end) {
        bytes += head(count);
        events += weight(begin) + weight(end);
        wire_count += 2;
    }

    void string(std::size_t size, bool binary = false) {
        bytes += head(size);
        auto const part = binary ? kind::bytes_part : kind::text_part;
        events += binary ? weight(kind::begin_bytes) + weight(kind::begin_bytes_chunk) +
                               weight(kind::end_bytes_chunk) + weight(kind::end_bytes)
                         : weight(kind::begin_text) + weight(kind::begin_text_chunk) +
                               weight(kind::end_text_chunk) + weight(kind::end_text);
        // Each 64-byte boundary strictly inside the payload adds one part.
        if (size != 0) {
            events += weight(part);
            extra += (((bytes + size - 1) / 64) - (bytes / 64)) * weight(part);
        }
        bytes += size;
        wire_count += 1 + size;
    }

    void file(model::file_entry const& value) {
        container(2, kind::begin_map, kind::end_map);
        string(4);  // name
        string(value.name.size());
        string(6);  // length
        bytes += head(value.size);
        events += weight(kind::unsigned_integer);
        ++wire_count;
    }

    template <class T>
    explicit totals(T const& value) {
        events = weight(kind::document_begin) + weight(kind::document_end);
        if constexpr (std::same_as<T, model::manifest>) {
            container(2, kind::begin_map, kind::end_map);
            string(5);  // files
            container(value.files.size(), kind::begin_array, kind::end_array);
            for (auto const& item : value.files) {
                file(item);
            }
            string(4);  // tags
            container(value.tags.size(), kind::begin_map, kind::end_map);
            for (auto const& [key, text] : value.tags) {
                string(key.size());
                string(text.size());
            }
        } else if constexpr (std::same_as<T, model::blob>) {
            container(2, kind::begin_map, kind::end_map);
            string(4);  // name
            string(value.name.size());
            string(4);  // data
            string(value.data.size(), true);
        } else {
            file(value);
        }
    }
};

void measure_events(sample::workload const& group, cbor::bytes_view const& input,
                    totals const& expected) {
    auto const parse = [&](std::size_t chunk, std::size_t total, bool verify) {
        auto const seen = events(input, chunk);
        if (verify) {
            require(seen == total, "parser trace");
        }
        sample::observe(seen);
    };
    group.measure("parser_events",
                  [&](bool verify) { parse(input.size(), expected.events, verify); });
    group.measure("parser_events_64",
                  [&](bool verify) { parse(64, expected.events + expected.extra, verify); });
    group.measure("cursor", [&](bool verify) {
        cbor::bytes_cursor cursor(input);
        std::size_t seen = 0;
        for (;;) {
            auto const result = cursor.next();
            require(result.has_value(), "cursor");
            if (!*result) {
                break;
            }
            seen += 1 + static_cast<std::size_t>((**result).type());
        }
        require(!verify || seen == expected.events, "cursor trace");
        sample::observe(seen);
    });
    group.measure("wire_cursor_drive", [&](bool verify) {
        code ec;
        cbor::adapters::wire_cursor cursor(input, ec);
        std::size_t count = 0;
        auto const visit = [&](wire::event const& event, code& /*error*/) {
            count += 1 + event.data.size();
            return wire::flow::next;
        };
        require(!ec && wire::drive(cursor, visit, ec) == wire::drive_status::completed && !ec,
                "Wire drive");
        if (verify) {
            require(cursor.done() && count == expected.wire_count, "wire trace");
        }
        sample::observe(count);
    });
}

template <class T>
void measure_encoders(sample::workload const& group, cbor::bytes_view const& input,
                      T const& value) {
    std::vector<std::uint8_t> storage(input.size());
    auto const push = [&](auto write, bool verify) {
        // A previous encoder can leave a valid buffer behind even if this write skips bytes.
        if (verify) {
            for (std::size_t i = 0; i != storage.size(); ++i) {
                storage[i] = static_cast<std::uint8_t>(~input[i]);
            }
        }
        cbor::bytes_encoder encoder{cbor::span_sink(cbor::writable_bytes(storage))};
        write(encoder);
        auto const n = encoder.finish();
        require(n && *n == input.size() && (!verify || std::ranges::equal(input, storage)),
                "encoder bytes");
        sample::observe(storage);
    };
    group.measure("encoder_wire", [&](bool verify) {
        push([&](auto& e) { require(cbor::adapters::write(e, value).has_value(), "write"); },
             verify);
    });
    if constexpr (std::same_as<T, model::manifest>) {
        group.measure("encoder_direct",
                      [&](bool verify) { push([&](auto& e) { direct(e, value); }, verify); });
    }
}

template <class T>
void run(std::string_view name, T const& value, std::size_t repeat) {
    auto const source = webcpp::codecs::encode(cbor::format(), value);
    require(source.has_value(), "fixture");
    cbor::bytes_view const input(*source);
    sample::workload const group{.name = name, .bytes = input.size(), .iterations = repeat};
    group.conversions<cbor::adapters::serializer>(cbor::format(), input, value);

    totals const expected(value);
    require(input.size() == expected.bytes && input.front() == 0xa2, "fixture layout");
    measure_events(group, input, expected);

    auto const view = cbor::views::read(input);
    require(view.has_value(), "lazy view");
    auto const root = view->root().as_map();
    require(root.has_value(), "map");
    auto const count = cbor::views::measure_index(*root);
    require(count && *count == 2, "index size");
    std::vector<cbor::views::index_record> slots(*count);
    cbor::views::index_workspace workspace(slots);
    // Reading the root and scanning its two prepared entries can each take
    // less than a clock tick with the short batches used for full conversions.
    sample::workload const views{.name = name, .bytes = input.size(), .iterations = 16'384};
    views.measure("view_lazy", [&](bool verify) {
        auto const item = cbor::views::read(input);
        require(item.has_value(), "view");
        if (verify) {
            auto const extent = item->root().encoded_bytes();
            require(extent && std::ranges::equal(*extent, input), "lazy extent");
        }
        sample::retain(*item);
    });
    auto check_index = [&](auto const& index) {
        // All three root maps use one header byte followed by two contiguous pairs.
        auto rest = input.subspan(1);
        for (auto const& entry : index) {
            for (auto const span : {entry.key.encoded_bytes(), entry.value.encoded_bytes()}) {
                require(!span.empty() && span.data() == rest.data() && span.size() <= rest.size(),
                        "indexed extent");
                rest = rest.subspan(span.size());
            }
        }
        require(rest.empty(), "indexed coverage");
    };
    group.measure("view_index_fixed", [&](bool verify) {
        auto const index = root->indexed(workspace);
        require(index && index->size() == slots.size(), "map index");
        if (verify) {
            check_index(*index);
        }
        sample::retain(*index);
    });
    auto const index = root->indexed(workspace);
    require(index.has_value(), "index");
    views.measure("index_reuse", [&](bool verify) {
        std::size_t bytes = 0;
        for (auto const& entry : *index) {
            bytes += entry.key.encoded_bytes().size() + entry.value.encoded_bytes().size();
        }
        if (verify) {
            require(bytes == input.size() - 1, "reused index coverage");
        }
        sample::observe(bytes);
    });
    group.measure("project_only", [&](bool verify) {
        T out{};
        code ec;
        cbor::adapters::project(view->root(), out, ec);
        require(!ec && (!verify || out == value), "project");
        sample::retain(out);
    });
    measure_encoders(group, input, value);
}

}  // namespace

// An escaping exception invalidates the run. Preserve the benchmark's process failure.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    using parser = decltype(parser_for(std::declval<std::size_t&>()));
    if (!sample::begin<parser, cbor::bytes_cursor, cbor::views::index_record,
                       cbor::adapters::serializer>(argc, argv)) {
        return 0;
    }
    run("small", small_value(), 300);
    run("records", records_value(), 3);
    run("binary", binary_value(), 4);
}
