// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The encoder misuse fuzz target. The input is a program of encoder
// operations with arbitrary arguments and options. Whatever the sequence:
// the first failure is returned by every later operation until reset; the
// sink receives exactly the bytes the encoder counts; a root reported done
// is exactly one valid document that obeys the selected profile and modes;
// and an unfinished root never passes finish().

#include "support/common.hpp"

#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

namespace {

using namespace test;
using enc = mp::encoder<mp::append_sink<bytes>>;

void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

/** Reads arguments from the program, with zeroes past its end. */
struct reader {
    std::span<std::uint8_t const> program;
    std::size_t at{};

    [[nodiscard]] bool more() const { return at < program.size(); }

    std::uint8_t byte() { return at < program.size() ? program[at++] : 0; }

    std::uint64_t word(std::size_t n) {
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < n; ++i) {
            v = (v << 8u) | byte();
        }
        return v;
    }

    bytes data(std::size_t n) {
        bytes out;
        for (std::size_t i = 0; i < n; ++i) {
            out.push_back(static_cast<std::byte>(byte()));
        }
        return out;
    }
};

boost::system::result<void> step(enc& e, reader& r) {
    auto const f = static_cast<mp::format>(r.byte() % 36);
    switch (r.byte() % 22) {
        case 0: return e.nil();
        case 1: return e.boolean((r.byte() & 1u) != 0);
        case 2: return e.integer(static_cast<std::int64_t>(r.word(1 + (r.byte() % 8))));
        case 3: return e.integer(r.word(1 + (r.byte() % 8)));
        case 4: return e.integer(static_cast<std::int64_t>(r.word(1 + (r.byte() % 8))), f);
        case 5: return e.float32(std::bit_cast<float>(static_cast<std::uint32_t>(r.word(4))));
        case 6: return e.floating(std::bit_cast<double>(r.word(8)));
        case 7: return e.floating(mp::float_bits{.width = r.byte(), .bits = r.word(8)});
        case 8: {
            auto const d = r.data(r.byte() % 40);
            return e.str(mp::as_text(d));
        }
        case 9: {
            auto const d = r.data(r.byte() % 40);
            return e.str(mp::as_text(d), f);
        }
        case 10: {
            auto const d = r.data(r.byte() % 20);
            return e.bin(d);
        }
        case 11: {
            auto const type = static_cast<std::int8_t>(r.byte());
            auto const d = r.data(r.byte() % 20);
            return ((r.byte() & 1u) != 0) ? e.ext(type, d) : e.ext(type, d, f);
        }
        case 12: {
            auto const seconds = static_cast<std::int64_t>(r.word(1 + (r.byte() % 8)));
            return e.timestamp(
                {.seconds = seconds, .nanoseconds = static_cast<std::uint32_t>(r.word(4))});
        }
        case 13: return e.begin_array(r.byte() % 5);
        case 14: return e.begin_map(r.byte() % 4);
        case 15: return e.begin_array(r.byte() % 5, f);
        case 16: return e.end_array();
        case 17: return e.end_map();
        case 18: return e.begin_str(r.byte() % 6);
        case 19: return e.begin_ext(static_cast<std::int8_t>(r.byte()), r.byte() % 6);
        case 20: {
            auto const d = r.data(r.byte() % 4);
            return e.write_payload(d);
        }
        default: return e.finish();
    }
}

// Every map in a deterministic document has strictly increasing encoded keys.
void check_profile(mp::views::value_view v, mp::encode_options const& options) {
    if (v.is_map()) {
        mp::byte_view previous;
        bool first = true;
        for (auto [key, value] : *v.as_map()) {
            if (options.profile == mp::encoding_profile::deterministic) {
                auto const k = key.encoded_bytes();
                require(first || mp::as_text(previous) < mp::as_text(k));
                previous = k;
            }
            first = false;
        }
    }
    if (options.compatibility) {
        require(v.format() != mp::format::str8 && !v.is_bin());
    }
    if (options.validate_utf8 && v.is_str()) {
        require(v.as_utf8().has_value());
    }
}

void check_root(mp::byte_view out, mp::encode_options const& options) {
    mp::parse_options reading = unlimited();
    reading.timestamps = options.timestamps;
    auto doc = mp::views::parse_view(out, reading);
    require(doc.has_value());
    auto const root = doc->root();
    check_profile(root, options);
    for (auto const v : mp::views::descendants(root)) {
        check_profile(v, options);
    }
}

}  // namespace

// libFuzzer calls the target by this name.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size > 4096) {
        return 0;
    }
    reader r{.program = std::span(data, size)};
    auto const flags = r.byte();
    mp::encode_options options;
    options.profile =
        ((flags & 1u) != 0) ? mp::encoding_profile::deterministic : mp::encoding_profile::general;
    options.compatibility = (flags & 2u) != 0;
    options.validate_utf8 = (flags & 4u) != 0;
    options.timestamps =
        ((flags & 8u) != 0) ? mp::timestamp_policy::opaque : mp::timestamp_policy::validate;
    options.max_depth = 1 + (flags >> 4u);
    bytes out;
    mp::append_sink<bytes> const sink(out);
    enc e(sink, options);
    std::size_t root_start = 0;
    std::size_t frozen = 0;
    error_code first;
    while (r.more()) {
        if (r.byte() % 31 == 0) {
            if (e.done()) {
                check_root(mp::byte_view(out).subspan(root_start), options);
            }
            e.reset();
            root_start = out.size();
            first.clear();
            continue;
        }
        auto const result = step(e, r);
        if (first) {
            // The first failure is sticky and nothing more reaches the sink.
            require(!result && result.error() == first);
            require(out.size() == frozen);
        } else if (!result) {
            first = result.error();
            frozen = out.size();
        }
        require(e.error() == first);
        if (!first) {
            require(e.bytes_written() == out.size() - root_start);
        }
    }
    auto const finished = e.finish();
    require(finished.has_value() == e.done());
    if (e.done()) {
        check_root(mp::byte_view(out).subspan(root_start), options);
    }
    return 0;
}
