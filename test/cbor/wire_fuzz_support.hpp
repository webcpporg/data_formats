// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Agreement checks of the Wire mapping over arbitrary bytes, shared by the
// LibFuzzer entry and the deterministic robustness test: the push handler
// and the pull cursor accept the same inputs with the same logical events,
// forwarding preserves every byte on success, and strict typed parsing
// agrees with lazy projection and with Codecs.

#ifndef WEBCPP_DATA_FORMATS_CBOR_TEST_WIRE_FUZZ_SUPPORT_HPP
#define WEBCPP_DATA_FORMATS_CBOR_TEST_WIRE_FUZZ_SUPPORT_HPP

#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
#include <webcpp/data_formats/cbor/views/item.hpp>

#include "wire_model.hpp"

#include <webcpp/wire/bridge.hpp>
#include <webcpp/wire/cursor.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace wire_fuzz {

namespace cbor = webcpp::data_formats::cbor;
namespace wire = webcpp::wire;

/** Stops the run with the input in hexadecimal. */
[[noreturn]] inline void fail(char const* what, cbor::bytes_view input) {
    (void)std::fprintf(stderr, "wire disagreement: %s: ", what);
    for (auto const byte : input) {
        (void)std::fprintf(stderr, "%02x", static_cast<unsigned>(byte));
    }
    (void)std::fprintf(stderr, "\n");
    std::abort();
}

/** One logical event: fragments joined, offsets dropped. */
struct logical_event {
    wire::event_kind kind{};
    wire::position where{};
    std::uint32_t depth{};
    bool negative{};
    bool non_preferred{};
    std::uint8_t width{};
    std::int64_t subtype{};
    std::uint64_t argument{};
    std::optional<std::uint64_t> count{};
    std::vector<std::byte> data{};
    bool operator==(logical_event const&) const = default;
};

/** A visitor that records logical events and can stop after each one. */
struct collector {
    std::vector<logical_event> events{};
    std::vector<std::byte> pending{};
    bool stop_each{};

    wire::flow operator()(wire::event const& e, boost::system::error_code& /*ec*/) {
        if (e.kind == wire::event_kind::text || e.kind == wire::event_kind::bytes) {
            pending.insert(pending.end(), e.data.begin(), e.data.end());
            if (e.partial) {
                return stop_each ? wire::flow::stop : wire::flow::next;
            }
        }
        logical_event out{
            .kind = e.kind,
            .where = e.where,
            .depth = e.depth,
            .negative = e.negative,
            .non_preferred = e.non_preferred,
            .width = e.width,
            .subtype = e.subtype,
            .argument = e.argument,
            .count = e.count,
            .data = {},
        };
        if (e.kind == wire::event_kind::text || e.kind == wire::event_kind::bytes) {
            out.data.swap(pending);
            // A partial event cannot know the definite length of an indefinite string.
            out.count = e.count;
        } else {
            out.data.assign(e.data.begin(), e.data.end());
        }
        events.push_back(std::move(out));
        return stop_each ? wire::flow::stop : wire::flow::next;
    }
};

/** Bounded limits for hostile input. */
inline cbor::read_options limits() {
    cbor::read_options options;
    options.max_input_bytes = 4096;
    options.max_string_bytes = 4096;
    options.max_items = 4096;
    return options;
}

/** Pull every event; false on failure. */
inline bool pull(cbor::bytes_view input, collector& out) {
    boost::system::error_code ec;
    cbor::adapters::wire_cursor cursor(input, ec, limits());
    if (ec) {
        return false;
    }
    auto const status = wire::drive(cursor, out, ec);
    if (status == wire::drive_status::stopped) {
        fail("collector stopped a pull", input);
    }
    return !ec;
}

/** Push in small writes, stopping after every event; false on failure. */
inline bool push(cbor::bytes_view input, collector& out) {
    out.stop_each = true;
    cbor::adapters::wire_parser<collector&> parser(cbor::adapters::wire_handler<collector&>(out),
                                                   limits());
    std::size_t at = 0;
    std::size_t writes = 0;
    for (;;) {
        auto const length = (std::min)(input.size() - at, 1 + (at % 7));
        auto const progress = parser.write_some(input.subspan(at, length));
        if (!progress) {
            return false;
        }
        at += progress->consumed;
        if (progress->status == cbor::parse_status::item_complete) {
            break;
        }
        if (progress->status == cbor::parse_status::need_input && at == input.size()) {
            break;
        }
        if (++writes > (8 * input.size()) + 64) {
            fail("push made no progress", input);
        }
    }
    return parser.finish().has_value() && at == input.size();
}

/** Forward pulled events into a general-profile encoder; empty on refusal. */
inline std::vector<std::uint8_t> forward(cbor::bytes_view input) {
    std::vector<std::uint8_t> out((2 * input.size()) + 64);
    cbor::bytes_encoder encoder{cbor::span_sink(cbor::writable_bytes(out))};
    cbor::adapters::event_writer<cbor::bytes_encoder> writer{encoder};
    wire::encoder_visitor<decltype(writer)> visitor{writer};
    boost::system::error_code ec;
    cbor::adapters::wire_cursor cursor(input, ec, limits());
    if (ec || wire::drive(cursor, visitor, ec) != wire::drive_status::completed || ec) {
        return {};
    }
    auto const finished = encoder.finish();
    if (!finished) {
        return {};
    }
    out.resize(*finished);
    return out;
}

/** Equality that compares floating values by their bits. */
template <class T>
bool same(T const& a, T const& b) {
    if constexpr (std::floating_point<T>) {
        return std::bit_cast<std::uint64_t>(static_cast<double>(a)) ==
               std::bit_cast<std::uint64_t>(static_cast<double>(b));
    } else {
        return a == b;
    }
}

/** Strict typed parsing agrees with lazy projection and Codecs.

    Called only for input the cursor accepts: well formed, valid UTF-8 and
    within the limits. A strict failure is then the destination's, so the
    projection must fail with the same code, not only succeed alike.
*/
template <class T>
void typed(cbor::bytes_view input) {
    T strict{};
    auto const parsed =
        cbor::adapters::detail::parse_typed<cbor::default_traits>(strict, input, limits(), {});
    cbor::format format;
    format.reading = limits();
    auto const decoded = webcpp::codecs::decode<T>(format, input);
    if (parsed.has_value() != decoded.has_value() || (decoded && !same(*decoded, strict))) {
        fail("parse_typed and codecs disagree", input);
    }
    if (!parsed && decoded.error() != parsed.error().code) {
        fail("parse_typed and codecs fail differently", input);
    }
    auto document = cbor::views::read(input, limits());
    T lazy{};
    boost::system::error_code ec;
    if (document) {
        cbor::adapters::project(document->root(), lazy, ec);
    }
    if (!document) {
        fail("a well-formed input has no view", input);
    }
    if (!parsed) {
        if (ec != parsed.error().code) {
            fail("strict and lazy failures differ", input);
        }
        return;
    }
    if (ec || !same(lazy, strict)) {
        fail("strict success without equal projection", input);
    }
    auto const again = webcpp::codecs::encode(cbor::format(), strict);
    if (!again) {
        fail("a decoded value does not encode", input);
    }
    auto const round = webcpp::codecs::decode<T>(cbor::format(), *again);
    if (!round || !same(*round, strict)) {
        fail("a decoded value does not round trip", input);
    }
}

/** Every agreement check over one input. */
inline void check(cbor::bytes_view input) {
    if (input.size() > 4096) {
        return;
    }
    collector pulled;
    collector pushed;
    bool const pull_ok = pull(input, pulled);
    bool const push_ok = push(input, pushed);
    if (pull_ok != push_ok) {
        fail("cursor and handler acceptance", input);
    }
    if (!pull_ok) {
        return;
    }
    if (pulled.events != pushed.events) {
        fail("cursor and handler events", input);
    }
    auto const forwarded = forward(input);
    if (!forwarded.empty() && !std::ranges::equal(forwarded, input)) {
        fail("forwarding changed the encoding", input);
    }
    typed<model::manifest>(input);
    typed<std::vector<std::int64_t>>(input);
    typed<std::map<std::string, std::string>>(input);
    typed<std::map<std::int64_t, std::vector<std::byte>>>(input);
    typed<double>(input);
}

}  // namespace wire_fuzz

#endif  // WEBCPP_DATA_FORMATS_CBOR_TEST_WIRE_FUZZ_SUPPORT_HPP
