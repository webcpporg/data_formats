// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Differential and fuzz smoke checks of the Wire mapping. Inputs: the pinned
// corpus with single-bit flips and every truncation, seeded random buffers,
// seeded random valid documents, and seeded random manifests. Seeds are
// fixed below so every run checks the same inputs.

#include <webcpp/data_formats/cbor/config.hpp>

#include "corpus_data.hpp"
#include "test_trace.hpp"
#include "wire_fuzz_support.hpp"

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;

namespace {

/** The generator seed of every random input of this test. */
constexpr std::uint64_t seed = 0x57a6e5c0b0a11e5ULL;

/** xorshift64* with a fixed seed. */
struct xorshift {
    std::uint64_t state = seed;

    std::uint64_t next() {
        state ^= state >> 12U;
        state ^= state << 25U;
        state ^= state >> 27U;
        return state * 0x2545f4914f6cdd1dULL;
    }

    std::uint64_t below(std::uint64_t n) { return next() % n; }
};

/** Random valid documents written through the encoder in the general profile.

    The generator is iterative: open containers are kept in a bounded stack
    with the number of items each still needs.
*/
struct document_generator {
    xorshift& rng;
    bool indefinite_string{};

    struct frame {
        std::uint64_t remaining{};
        bool map{};
    };

    std::uint64_t argument() {
        switch (rng.below(5)) {
            case 0: return rng.below(24);
            case 1: return rng.below(256);
            case 2: return rng.below(65536);
            case 3: return rng.below(0x100000000ULL);
            default: return rng.next();
        }
    }

    std::string text() {
        static constexpr std::array<std::string_view, 4> pieces{
            "a",
            "\xc3\xa9",
            "\xe2\x82\xac",
            "\xf0\x9f\x98\x80",
        };
        std::string out;
        for (auto n = rng.below(5); n != 0; --n) {
            out += pieces[rng.below(pieces.size())];
        }
        return out;
    }

    std::vector<std::uint8_t> bytes() {
        std::vector<std::uint8_t> out(rng.below(6));
        for (auto& byte : out) {
            byte = static_cast<std::uint8_t>(rng.next());
        }
        return out;
    }

    cbor::float_bits floating() {
        static constexpr std::array widths{
            cbor::float_width::binary16,
            cbor::float_width::binary32,
            cbor::float_width::binary64,
        };
        static constexpr std::array<std::uint64_t, 3> masks{0xffffULL, 0xffffffffULL, ~0ULL};
        auto const which = rng.below(3);
        return {.width = widths[which], .bits = rng.next() & masks[which]};
    }

    cbor::result<void> simple(cbor::bytes_encoder& e) {
        switch (rng.below(5)) {
            case 0: return e.null();
            case 1: return e.undefined();
            case 2: return e.boolean(rng.below(2) == 0);
            case 3: return e.simple(static_cast<std::uint8_t>(rng.below(20)));
            default: return e.simple(static_cast<std::uint8_t>(32 + rng.below(224)));
        }
    }

    template <class Chunk>
    cbor::result<void> chunks(cbor::bytes_encoder& e, bool text_string, Chunk chunk) {
        indefinite_string = true;
        auto opened =
            text_string ? e.begin_text(cbor::indefinite) : e.begin_bytes(cbor::indefinite);
        for (auto n = rng.below(4); n != 0 && opened; --n) {
            opened = chunk();
        }
        if (!opened) {
            return opened;
        }
        return text_string ? e.end_text() : e.end_bytes();
    }

    /** Write one scalar or string. */
    cbor::result<void> scalar(cbor::bytes_encoder& e) {
        switch (rng.below(8)) {
            case 0: return e.unsigned_integer(argument());
            case 1: return e.negative_integer(argument());
            case 2: return e.floating_point(floating());
            case 3: return simple(e);
            case 4: return e.text(text());
            case 5: return e.bytes(bytes());
            case 6: return chunks(e, true, [&] { return e.text_chunk(text()); });
            default: return chunks(e, false, [&] { return e.bytes_chunk(bytes()); });
        }
    }

    /** Write one item: optional tags, then a scalar or an opened container. */
    void item(cbor::bytes_encoder& e, std::vector<frame>& open) {
        if (rng.below(8) == 0) {
            BOOST_TEST(e.tag(argument()).has_value());
        }
        if (open.size() >= 4 || rng.below(3) != 0) {
            BOOST_TEST(scalar(e).has_value());
            return;
        }
        auto const count = rng.below(4);
        bool const map = rng.below(2) == 0;
        bool const definite = rng.below(2) == 0;
        cbor::result<void> opened;
        if (map) {
            opened = definite ? e.begin_map(count) : e.begin_map(cbor::indefinite);
        } else {
            opened = definite ? e.begin_array(count) : e.begin_array(cbor::indefinite);
        }
        BOOST_TEST(opened.has_value());
        open.push_back({.remaining = map ? 2 * count : count, .map = map});
    }

    /** Write one complete root. */
    void document(cbor::bytes_encoder& e) {
        std::vector<frame> open;
        item(e, open);
        while (!open.empty()) {
            auto& top = open.back();
            if (top.remaining == 0) {
                BOOST_TEST((top.map ? e.end_map() : e.end_array()).has_value());
                open.pop_back();
                continue;
            }
            --top.remaining;
            item(e, open);
        }
    }
};

std::size_t corpus_and_mutations() {
    std::size_t cases = 0;
    for (auto const& fixture : corpus::cases) {
        auto input = corpus::unhex(fixture.hex);
        wire_fuzz::check(input);
        ++cases;
        for (std::size_t n = 0; n < input.size(); ++n) {
            wire_fuzz::check(cbor::bytes_view(input).first(n));
            ++cases;
        }
        for (std::size_t index = 0; index < input.size(); ++index) {
            if (index >= 8 && index + 2 < input.size()) {
                continue;
            }
            for (unsigned bit = 0; bit < 8; ++bit) {
                input[index] ^= static_cast<std::uint8_t>(1U << bit);
                wire_fuzz::check(input);
                ++cases;
                input[index] ^= static_cast<std::uint8_t>(1U << bit);
            }
        }
    }
    return cases;
}

std::size_t random_buffers() {
    xorshift rng;
    std::size_t cases = 0;
    for (unsigned sample = 0; sample < 4000; ++sample) {
        std::array<std::uint8_t, 48> bytes{};
        for (auto& byte : bytes) {
            byte = static_cast<std::uint8_t>(rng.next());
        }
        wire_fuzz::check(cbor::bytes_view(bytes).first(sample % 49));
        ++cases;
    }
    return cases;
}

std::size_t random_documents() {
    xorshift rng;
    std::size_t lossless = 0;
    std::vector<std::uint8_t> buffer(1U << 16U);
    for (unsigned sample = 0; sample < 1500; ++sample) {
        cbor::bytes_encoder encoder{cbor::span_sink(cbor::writable_bytes(buffer))};
        document_generator generate{.rng = rng};
        generate.document(encoder);
        auto const size = encoder.finish();
        BOOST_TEST(size.has_value());
        if (!size) {
            continue;
        }
        auto const document = cbor::bytes_view(buffer).first(*size);
        wire_fuzz::check(document);
        wire_fuzz::collector events;
        BOOST_TEST(wire_fuzz::pull(document, events));
        if (!generate.indefinite_string) {
            // Generated documents use preferred heads: forwarding is lossless.
            auto const forwarded = wire_fuzz::forward(document);
            BOOST_TEST(std::ranges::equal(forwarded, document));
            ++lossless;
        }
    }
    return lossless;
}

/** One random manifest through Codecs, the serializer and every agreement check. */
void manifest_property(model::manifest const& value, cbor::encoding_profile profile,
                       std::size_t buffer_size) {
    std::array<std::uint8_t, 4096> keys{};
    cbor::format format;
    format.encoding.profile = profile;
    format.workspace.key_bytes = cbor::writable_bytes(keys);
    auto const bytes = webcpp::codecs::encode(format, value);
    BOOST_TEST(bytes.has_value());
    if (!bytes) {
        return;
    }
    auto const back = webcpp::codecs::decode<model::manifest>(format, *bytes);
    BOOST_TEST(back.has_value() && *back == value);
    // A deterministic profile's output is valid under that profile.
    if (profile != cbor::encoding_profile::general) {
        BOOST_TEST(cbor::views::validate(*bytes, {}, {.profile = profile}).has_value());
    }
    // The pull serializer agrees at the given buffer size.
    cbor::adapters::serializer sr;
    sr.reset(&value, {.encoding = format.encoding, .workspace = format.workspace});
    std::vector<std::byte> chunk(buffer_size);
    std::vector<std::uint8_t> pulled;
    boost::system::error_code ec;
    while (!sr.done() && !ec) {
        for (auto const byte : sr.read(chunk, ec)) {
            pulled.push_back(std::to_integer<std::uint8_t>(byte));
        }
    }
    BOOST_TEST(!ec);
    BOOST_TEST(pulled == *bytes);
    wire_fuzz::check(*bytes);
}

void random_manifests() {
    xorshift rng;
    for (unsigned sample = 0; sample < 300; ++sample) {
        model::manifest value;
        document_generator names{.rng = rng};
        for (auto n = rng.below(4); n != 0; --n) {
            value.files.push_back({.name = names.text(), .size = rng.next() >> rng.below(64)});
        }
        for (auto n = rng.below(4); n != 0; --n) {
            value.tags.emplace(names.text(), names.text());
        }
        for (auto const profile : {
                 cbor::encoding_profile::general,
                 cbor::encoding_profile::rfc8949_core_deterministic,
                 cbor::encoding_profile::rfc8949_length_first,
             }) {
            manifest_property(value, profile, 1 + rng.below(9));
        }
    }
}

}  // namespace

int main() {
    auto const fuzzed = corpus_and_mutations() + random_buffers();
    BOOST_TEST(fuzzed > 10000U);
    BOOST_TEST(random_documents() > 100U);
    random_manifests();
    return boost::report_errors();
}
