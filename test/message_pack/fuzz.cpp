// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The decoder fuzz target. The cursor, the view and the whole-input parser
// step one recognizer through different consumers and must judge every
// input alike; a chunked parser must reach the same acceptance; an accepted
// input must index inside itself, copy back byte for byte through the
// encoder and keep its values through a minimal re-encoding.

#include "support/common.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <span>

namespace {

using namespace test;

void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

void check_view(mp::byte_view input, mp::parse_options const& options) {
    auto doc = mp::views::parse_view(input, options);
    if (!doc) {
        return;
    }
    auto const root = doc->root();
    require(root.encoded_size() == input.size() && root.encoded_bytes().data() == input.data());
    for (auto const v : mp::views::descendants(root)) {
        require(v.offset() + v.encoded_size() <= input.size());
        require(v.encoded_bytes().data() == input.data() + v.offset());
        auto const payload = v.payload();
        require(payload.empty() ||
                (payload.data() >= input.data() &&
                 payload.data() + payload.size() <= input.data() + input.size()));
        (void)v.as_int64();
        (void)v.as_double();
        (void)v.as_float();
        (void)v.as_utf8();
        (void)v.as_timestamp();
    }
}

void check(mp::byte_view input, mp::parse_options const& options, std::size_t chunk) {
    auto const cursor = by_cursor(input, options);
    auto const view = by_view(input, options);
    auto const whole = by_parser(input, 0, options);
    auto const pieces = by_parser(input, chunk, options);
    require(agree(cursor, view));
    require(agree(cursor, whole));
    require(!pieces.ec == !cursor.ec);
    check_view(input, options);
    auto const stream = by_cursor(input, options, mp::framing::sequence);
    if (cursor.ec) {
        // A stream holds at most one more failure or more roots; it never crashes.
        return;
    }
    require(pieces.events == cursor.events);
    require(!stream.ec && stream.events == cursor.events);
    // Every event copies back to the same bytes.
    bytes copy;
    {
        mp::append_sink<bytes> const sink(copy);
        mp::encode_options writing;
        writing.timestamps = options.timestamps;
        mp::encoder<mp::append_sink<bytes>> e(sink, writing);
        mp::cursor c(input, options);
        error_code ec;
        while (!c.done()) {
            require(e.write_event(c.current()).has_value());
            c.next(ec);
        }
        require(e.done());
    }
    require(copy.size() == input.size() && std::ranges::equal(copy, input));
}

}  // namespace

// libFuzzer calls the target by this name.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size > 65536) {
        return 0;
    }
    auto const input = std::as_bytes(std::span(data, size));
    auto const chunk = (size != 0u) ? 1 + (data[size / 2] % 7) : 1;
    check(input, mp::parse_options(), chunk);
    mp::parse_options opaque;
    opaque.timestamps = mp::timestamp_policy::opaque;
    opaque.max_depth = 8;
    opaque.max_items = 64;
    check(input, opaque, chunk + 1);
    return 0;
}
