// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/adapters/wire/cursor.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/event_writer.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>
#include <webcpp/wire/bridge.hpp>

#include <emscripten/emscripten.h>
#include <malloc.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../cbor/corpus_data.hpp"

namespace {
namespace cbor = webcpp::data_formats::cbor;
namespace wire = webcpp::wire;

// Copy payloads before advancing the cursor. No event stored in a document
// may refer to the caller's buffer or to another document.
struct owned_event {
    wire::event header;
    std::vector<std::byte> payload;

    explicit owned_event(wire::event const& event)
        : header(event), payload(event.data.begin(), event.data.end()) {
        header.data = {};
    }
};

using document = std::vector<owned_event>;

// The browser fixtures require a single root with unique encoded keys.
// This keeps integer and text keys distinct, including 1 and "1".
int decode(cbor::bytes_view input, document& out) {
    cbor::validation_options options;
    options.unique_keys = cbor::key_equivalence::encoded;
    auto const valid = cbor::views::validate(input, cbor::read_options(), options);
    if (!valid) {
        return -valid.error().code.value();
    }
    boost::system::error_code ec;
    cbor::adapters::wire_cursor cursor(input, ec);
    while (!ec && !cursor.done()) {
        out.emplace_back(cursor.current());
        cursor.next(ec);
    }
    return -ec.value();
}
}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE std::size_t fixture_count() {
    return corpus::cases.size();
}

EMSCRIPTEN_KEEPALIVE int exceptions_enabled() {
#ifdef WEBCPP_DATA_FORMATS_CBOR_NO_EXCEPTIONS
    return 0;
#else
    return 1;
#endif
}

// Negative values are CBOR read errors. Zero indicates an encoding or
// capacity failure. A null output still runs the complete writer.
EMSCRIPTEN_KEEPALIVE int roundtrip(std::uint8_t* input, std::size_t size, std::uint8_t* output,
                                   std::size_t capacity, int detach) {
    document events;
    if (auto const status = decode({input, size}, events); status != 0) {
        return status;
    }
    // Functional checks reuse the source immediately after decoding. Writing
    // must still reproduce every payload from the stored events.
    if (detach != 0) {
        std::fill_n(input, size, 0);
    }
    std::vector<std::uint8_t> bytes(size);
    cbor::bytes_encoder encoder{cbor::span_sink(cbor::writable_bytes(bytes))};
    cbor::adapters::event_writer writer{encoder};
    for (auto const& item : events) {
        auto event = item.header;
        event.data = item.payload;
        boost::system::error_code ec;
        wire::forward(event, writer, ec);
        if (ec) {
            return 0;
        }
    }
    auto const written = encoder.finish();
    if (!written || *written != size || (output != nullptr && capacity < size)) {
        return 0;
    }
    if (output != nullptr) {
        std::ranges::copy(bytes, output);
    }
    return static_cast<int>(*written);
}

// Allocator bytes while all independent event sequences remain live.
EMSCRIPTEN_KEEPALIVE std::size_t retained(std::uint8_t const* input, std::size_t size,
                                          std::size_t count) {
    auto const before = mallinfo().uordblks;
    std::vector<document> documents(count);
    for (auto& events : documents) {
        if (decode({input, size}, events) != 0) {
            return 0;
        }
    }
    auto const after = mallinfo().uordblks;
    return after > before ? after - before : 0;
}

}  // extern "C"
