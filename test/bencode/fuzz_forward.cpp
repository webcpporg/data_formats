// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/adapters/wire.hpp>
#include <webcpp/data_formats/bencode/cursor.hpp>
#include <webcpp/data_formats/bencode/sink.hpp>
#include <webcpp/data_formats/bencode/validate.hpp>

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The input is a program of generic events forwarded into the encoder,
// valid or not. Whatever the sequence, the writer refuses what Bencode
// cannot represent before the encoder sees it, the encoder keeps its first
// failure and writes nothing after it, and a sequence that completes yields
// one canonical document that reads back and forwards to the same bytes.
//
// The first byte selects budgets: bit 7 sets max_depth to its low three
// bits, bit 6 limits the output buffer to 8 times bits 3 to 5. Each later
// byte is one event: the low four bits choose the operation, the high four
// bits its argument.

namespace {
namespace be = webcpp::data_formats::bencode;
namespace wire = webcpp::wire;
using code = boost::system::error_code;
using namespace std::literals;

constexpr std::array strings{""sv, "a"sv, "ab"sv, "b"sv, "\0\xff"sv, "zz"sv};
constexpr std::array decimals{
    "0"sv,
    "-1"sv,
    "42"sv,
    "18446744073709551616"sv,
    "-18446744073709551617"sv,
    "-0"sv,
    "007"sv,
    ""sv,
    "-"sv,
    "1a"sv,
    "+1"sv,
    "99999999999999999999999999"sv,
};
constexpr auto u64max = std::numeric_limits<std::uint64_t>::max();
constexpr auto i64max = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
constexpr std::array<std::uint64_t, 7> arguments{0, 1, 41, i64max, i64max + 1, u64max - 1, u64max};

/** Decode one event; report whether the writer passes it to the encoder. */
bool decode(std::uint8_t op, wire::event& e) {
    using enum wire::event_kind;
    unsigned const arg = op >> 4U;
    auto const count = [&] -> std::optional<std::uint64_t> {
        if ((arg & 1U) != 0) {
            return arg >> 1U;
        }
        return std::nullopt;
    };
    e = {};
    switch (op & 0x0FU) {
        case 0:
            e.kind = begin_array;
            e.count = count();
            return true;
        case 1: e.kind = end_array; return true;
        case 2:
            e.kind = begin_map;
            e.count = count();
            return true;
        case 3: e.kind = end_map; return true;
        case 4: e = wire::make_unsigned(arguments[arg % arguments.size()]); return true;
        case 5:
            e.kind = integer;
            e.negative = true;
            e.argument = arguments[arg % arguments.size()];
            return true;
        case 6:
            e.kind = decimal;
            e.data = be::as_bytes(decimals[arg % decimals.size()]);
            return true;
        case 7: e = wire::make_bytes(be::as_bytes(strings[arg % strings.size()])); return true;
        case 8: e = wire::make_text(strings[arg % strings.size()]); return true;
        case 9: e.kind = null; return false;
        case 10: e.kind = boolean; return false;
        case 11:
            e.kind = floating;
            e.width = 64;
            return false;
        case 12: e.kind = tag; return false;
        case 13: e.kind = extension; return false;
        case 14:
            e = wire::make_bytes(be::as_bytes(strings[arg % strings.size()]));
            e.partial = true;
            return false;
        default: e.kind = (arg & 1U) != 0 ? native : undefined; return false;
    }
}

/** Forward the generic events of a document into a fresh encoder. */
std::vector<std::byte> again(be::byte_view document) {
    std::vector<std::byte> storage(document.size());
    be::span_sink sink(storage);
    be::encoder<be::span_sink> out(sink);
    be::adapters::event_writer<be::span_sink> writer(out);
    be::cursor native(document);
    code ec;
    be::adapters::wire_cursor events(native, ec);
    wire::encoder_visitor<decltype(writer)> pump{writer};
    if (ec || wire::drive(events, pump, ec) != wire::drive_status::completed || ec ||
        !out.finish()) {
        std::abort();
    }
    storage.resize(sink.bytes_written());
    return storage;
}

/** Forward each event of the program; return the encoder's first failure. */
std::optional<code> run(std::span<std::uint8_t const> program, be::span_sink const& sink,
                        be::adapters::event_writer<be::span_sink>& writer) {
    std::optional<code> first;
    for (auto const op : program) {
        wire::event e{};
        bool const reaches = decode(op, e);
        auto const before = sink.bytes_written();
        code ec;
        wire::forward(e, writer, ec);
        if (!reaches) {
            // Refused before the encoder: nothing written, nothing stored.
            if (ec != wire::errc::unsupported_value || sink.bytes_written() != before) {
                std::abort();
            }
            continue;
        }
        if (first) {
            // The first failure is sticky and nothing more is written.
            if (ec != *first || sink.bytes_written() != before) {
                std::abort();
            }
            continue;
        }
        if (ec) {
            first = ec;
        }
    }
    return first;
}
}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size == 0 || size > 4096) {
        return 0;
    }
    be::serialize_options opts;
    std::size_t capacity = 65536;
    if ((data[0] & 0x80U) != 0) {
        opts.limits.max_depth = data[0] & 0x07U;
    }
    if ((data[0] & 0x40U) != 0) {
        capacity = std::size_t{8} * ((static_cast<unsigned>(data[0]) >> 3U) & 0x07U);
    }
    std::vector<std::byte> storage(capacity);
    be::span_sink sink(storage);
    be::encoder<be::span_sink> out(sink, opts);
    be::adapters::event_writer<be::span_sink> writer(out);
    auto const first = run(std::span(data, size).subspan(1), sink, writer);

    auto const finished = out.finish();
    if (first) {
        if (finished || code(finished.error().code) != *first || out.done()) {
            std::abort();
        }
        return 0;
    }
    if (!finished) {
        if (finished.error().code != be::errc::incomplete_document || out.done()) {
            std::abort();
        }
        return 0;
    }
    // A completed program wrote one canonical document that reads back.
    auto const written = std::span(storage).first(sink.bytes_written());
    if (!out.done() || out.bytes_written() != written.size() || !be::validate_canonical(written)) {
        std::abort();
    }
    auto const copy = again(written);
    if (copy.size() != written.size() ||
        (!copy.empty() && std::memcmp(copy.data(), written.data(), copy.size()) != 0)) {
        std::abort();
    }
    return 0;
}
