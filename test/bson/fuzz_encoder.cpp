// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Fuzz entry for encoder misuse: the bytes choose a sequence of operations,
// arguments and an output capacity. The encoder must never crash, must keep
// its first failure, and whatever it completes must be valid canonical BSON
// that every reader accepts and that re-encodes to itself.

#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
using namespace webcpp::test;

struct reader {
    std::uint8_t const* data;
    std::size_t size;
    std::size_t at{};

    std::uint8_t byte() { return at < size ? data[at++] : 0; }

    std::string text() {
        std::size_t const n = byte() % 6u;
        std::string s;
        for (std::size_t i = 0; i < n; ++i) {
            s += static_cast<char>(byte());
        }
        return s;
    }
};

template <class Sink>
void run(bson::encoder<Sink>& e, reader& in) {
    error_code first;
    while (in.at < in.size) {
        boost::system::result<void> r;
        auto const op = in.byte() % 24;
        switch (op) {
            case 0: r = e.begin_document(); break;
            case 1: r = e.end_document(); break;
            case 2: r = e.begin_array(); break;
            case 3: r = e.end_array(); break;
            case 4:
            case 5: r = e.key(in.text()); break;
            case 6: r = e.int32(static_cast<std::int32_t>(in.byte())); break;
            case 7: r = e.int64(-static_cast<std::int64_t>(in.byte())); break;
            case 8: r = e.float64(in.byte() / 3.0); break;
            case 9: r = e.string(in.text()); break;
            case 10: {
                auto const t = in.text();
                r = e.binary(bson::as_bytes(t), in.byte());
                break;
            }
            case 11: r = e.boolean(in.byte() & 1U); break;
            case 12: r = e.null(); break;
            case 13: r = e.undefined(); break;
            case 14: {
                auto const p = in.text();
                r = e.regex(p, in.text());
                break;
            }
            case 15: r = e.db_pointer(in.text(), {}); break;
            case 16: r = e.javascript(in.text()); break;
            case 17: r = e.symbol(in.text()); break;
            case 18: r = e.begin_code_with_scope(in.text()); break;
            case 19: r = e.end_code_with_scope(); break;
            case 20: r = e.timestamp({in.byte(), in.byte()}); break;
            case 21: r = e.datetime(in.byte()); break;
            case 22: r = in.byte() & 1U ? e.min_key() : e.max_key(); break;
            default: r = e.decimal128({}); break;
        }
        if (first) {
            // The first failure is kept, whatever is called next.
            if (r || r.error() != first || e.error() != first) {
                std::abort();
            }
            continue;
        }
        if (!r) {
            first = r.error();
        }
        if (e.done()) {
            return;
        }
    }
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size > 4096) {
        return 0;
    }
    reader in{.data = data, .size = size};
    auto const capacity = in.byte();
    bson::encode_options o;
    o.limits.max_depth = 1 + (in.byte() % 8);
    std::vector<std::byte> grown;
    bson::append_sink<std::vector<std::byte>> growable(grown);
    std::vector<std::byte> storage(capacity);
    bson::span_sink fixed(storage);
    bson::byte_view produced;
    bool done = false;
    if ((capacity & 1U) != 0) {
        bson::encoder<bson::span_sink> e(fixed, o);
        run(e, in);
        done = e.done();
        produced = fixed.written();
    } else {
        bson::encoder<bson::append_sink<std::vector<std::byte>>> e(growable, o);
        run(e, in);
        done = e.done();
        produced = grown;
    }
    if (!done) {
        return 0;
    }
    auto const p = via_parser(produced);
    auto const c = via_cursor(produced);
    auto const v = via_view(produced);
    if (!p.ok || !c.ok || !v.ok || p.trace != c.trace || c.trace != v.trace) {
        std::abort();
    }
    error_code ec;
    auto const again = reencode(produced, ec);
    if (ec || !std::ranges::equal(again, produced)) {
        std::abort();
    }
    return 0;
}
