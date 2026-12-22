// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/adapters/wire.hpp>
#include <webcpp/data_formats/bencode/cursor.hpp>
#include <webcpp/data_formats/bencode/sink.hpp>
#include <webcpp/data_formats/bencode/validate.hpp>
#include <webcpp/data_formats/bencode/views.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

// Every input path shares one grammar but uses a different consumer. The
// strict validator, the compact index, the pull cursor in both framings and
// the Wire adapter must accept exactly the same inputs, and every accepted
// node or event must point inside the unchanged source.

namespace {
namespace be = webcpp::data_formats::bencode;
namespace wire = webcpp::wire;
using code = boost::system::error_code;

/** One event with absolute offsets. */
struct seen {
    be::event_kind type{};
    std::byte const* data{};
    std::size_t size{}, begin{}, end{}, payload{}, count{};
    bool nonminimal{};
    bool operator==(seen const&) const = default;
};

seen record(be::event const& e, std::size_t base) {
    using enum be::event_kind;
    bool const scalar = e.type == integer_begin || e.type == integer_part ||
                        e.type == integer_end || e.type == bytes_begin || e.type == bytes_part ||
                        e.type == bytes_end || e.type == key;
    return {
        .type = e.type,
        .data = e.data.empty() ? nullptr : e.data.data(),
        .size = e.data.size(),
        .begin = e.begin + base,
        .end = e.end + base,
        .payload = scalar ? e.payload + base : e.payload,
        .count = e.count,
        .nonminimal = e.nonminimal,
    };
}

/** The events and the failure of a reading, with absolute offsets. */
struct trace {
    std::vector<seen> events;
    std::optional<be::diagnostic> failure;
};

bool same(std::optional<be::diagnostic> const& a, std::optional<be::diagnostic> const& b) {
    if (a.has_value() != b.has_value()) {
        return false;
    }
    return !a || (a->code == b->code && a->offset == b->offset && a->where == b->where &&
                  a->consumed == b->consumed);
}

/** Read one root, or every root of a sequence, with read_all. */
trace by_reader(be::byte_view input, be::cursor_mode mode) {
    trace t;
    std::size_t base = 0;
    auto keep = [&](be::event const& e) -> be::result<be::flow> {
        t.events.push_back(record(e, base));
        return be::flow::next;
    };
    be::parse_options opts;
    if (mode == be::cursor_mode::single) {
        auto const r = be::read_all(keep, input, opts);
        if (!r) {
            t.failure = r.error();
        }
        return t;
    }
    opts.mode = be::framing::prefix;
    while (base < input.size()) {
        auto r = be::read_all(keep, input.subspan(base), opts);
        if (!r) {
            auto d = r.error();
            d.offset.value += base;
            d.consumed += base;
            t.failure = d;
            break;
        }
        base += r->consumed;
    }
    return t;
}

trace by_cursor(be::byte_view input, be::cursor_mode mode) {
    trace t;
    code ec;
    be::cursor c(input, be::parse_options(), mode, ec);
    while (!c.done()) {
        t.events.push_back(record(c.current(), 0));
        c.next(ec);
    }
    if (ec != c.last_error()) {
        std::abort();
    }
    t.failure = c.failure();
    return t;
}

/** Copy the generic events of the cursor into an encoder. */
struct forwarded {
    std::vector<std::byte> storage;
    be::span_sink sink;
    be::encoder<be::span_sink> encoder;
    be::adapters::event_writer<be::span_sink> writer;
    code ec;
    std::optional<be::diagnostic> failure;

    forwarded(be::byte_view input, be::parse_options const& opts)
        : storage(input.size()), sink(storage), encoder(sink), writer(encoder) {
        be::cursor native(input, opts);
        be::adapters::wire_cursor events(native, ec);
        wire::encoder_visitor<decltype(writer)> pump{writer};
        if (!ec) {
            wire::drive(events, pump, ec);
        }
        failure = events.failure();
        if (!ec && !encoder.finish()) {
            std::abort();
        }
    }

    [[nodiscard]] bool exact(be::byte_view input) const {
        return sink.bytes_written() == input.size() &&
               (input.empty() || std::memcmp(storage.data(), input.data(), input.size()) == 0);
    }
};

/** The cursor delivers the events and the failure of read_all, in both framings. */
void check_cursor(be::byte_view input, be::result<void> const& valid) {
    for (auto const mode : {be::cursor_mode::single, be::cursor_mode::sequence}) {
        auto const expected = by_reader(input, mode);
        auto const actual = by_cursor(input, mode);
        if (actual.events != expected.events || !same(actual.failure, expected.failure)) {
            std::abort();
        }
        if (mode == be::cursor_mode::single && actual.failure.has_value() == valid.has_value()) {
            std::abort();
        }
    }
}

/** The Wire adapter accepts the same inputs, reports the native failure and
    forwards an accepted input byte for byte. */
void check_forwarding(be::byte_view input, be::result<void> const& valid) {
    forwarded strict(input, {});
    if (!strict.ec != valid.has_value()) {
        std::abort();
    }
    if (valid ? !strict.exact(input)
              : (!strict.failure || strict.failure->code != valid.error().code ||
                 strict.failure->offset != valid.error().offset)) {
        std::abort();
    }

    // Under inspection the adapter still refuses a redundant length zero.
    be::parse_options inspect;
    inspect.policy = be::parsing_mode::inspect;
    forwarded flagged(input, inspect);
    if (!flagged.ec != valid.has_value() || (valid && !flagged.exact(input))) {
        std::abort();
    }
    if (!valid && valid.error().code != be::errc::non_canonical_encoding &&
        (!flagged.failure || flagged.failure->code != valid.error().code ||
         flagged.failure->offset != valid.error().offset)) {
        std::abort();
    }
}

/** Every node of the index points inside the unchanged source. */
void check_index(be::byte_view input, be::views::document_view const& doc) {
    auto const root = doc.root();
    if (root.encoded_size() != input.size() || root.encoded_bytes().data() != input.data()) {
        std::abort();
    }
    for (auto const v : be::views::descendants(root)) {
        auto const where = v.source_range();
        if (where.end.value > input.size() || where.begin.value >= where.end.value ||
            v.encoded_bytes().data() != input.data() + where.begin.value) {
            std::abort();
        }
        if (v.is_integer()) {
            (void)v.try_to_number<std::int64_t>();
        }
    }
}
}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size > 65536) {
        return 0;
    }
    auto const input = std::as_bytes(std::span(data, size));
    auto const valid = be::validate_canonical(input);
    auto doc = be::views::parse_view(input);
    if (valid.has_value() != doc.has_value()) {
        std::abort();
    }
    check_cursor(input, valid);
    check_forwarding(input, valid);
    if (doc) {
        check_index(input, *doc);
    }
    return 0;
}
