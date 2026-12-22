// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>

namespace {
namespace cbor = webcpp::data_formats::cbor;

/** A completed encoder must produce structurally valid bytes in its selected profile. */
cbor::result<void> finish(cbor::bytes_encoder& encoder, cbor::bytes_view output) {
    const auto result = encoder.finish();
    if (!result) {
        return result.error();
    }
    cbor::validation_options validation;
    validation.profile = encoder.profile();
    if (!cbor::views::validate(output.first(*result), cbor::read_options(), validation)) {
        std::abort();
    }
    return {};
}

/** A failed operation must remain sticky and leave its accepted output unchanged. */
void check_sticky(cbor::bytes_encoder& encoder, cbor::diagnostic const& first) {
    const auto before = encoder.bytes_written();
    const auto next = encoder.null();
    const auto done = encoder.finish();
    if (next || done || encoder.bytes_written() != before || next.error().code != first.code ||
        done.error().code != first.code || next.error().offset != first.offset ||
        done.error().offset != first.offset) {
        std::abort();
    }
}

/** Applies one bounded generated event, including unbalanced and invalid state transitions. */
cbor::result<void> operation(cbor::bytes_encoder& encoder, unsigned opcode, std::uint8_t value,
                             cbor::bytes_view part, cbor::writable_bytes output) {
    std::uint64_t bits = 0;
    for (auto const byte : part) {
        bits = (bits << 8U) | byte;
    }
    const auto text = std::string_view(reinterpret_cast<char const*>(part.data()), part.size());
    switch (opcode) {
        case 0: return encoder.unsigned_integer(bits);
        case 1: return encoder.negative_integer(bits);
        case 2:
            return encoder.floating_point(
                {.width = cbor::float_width::binary16, .bits = bits & 0xffffU});
        case 3:
            return encoder.floating_point(
                {.width = cbor::float_width::binary32, .bits = bits & 0xffffffffU});
        case 4: return encoder.floating_point({.width = cbor::float_width::binary64, .bits = bits});
        case 5: return encoder.boolean(value != 0);
        case 6: return encoder.null();
        case 7: return encoder.undefined();
        case 8: return encoder.simple(value);
        case 9: return encoder.tag(bits);
        case 10: return encoder.begin_array(value % 8U);
        case 11: return encoder.begin_array(cbor::indefinite);
        case 12: return encoder.end_array();
        case 13: return encoder.begin_map(value % 8U);
        case 14: return encoder.begin_map(cbor::indefinite);
        case 15: return encoder.end_map();
        case 16: return encoder.text(text);
        case 17: return encoder.begin_text(value);
        case 18: return encoder.begin_text(cbor::indefinite);
        case 19: return encoder.text_part(text);
        case 20: return encoder.begin_text_chunk(value % 9U);
        case 21: return encoder.end_text_chunk();
        case 22: return encoder.end_text();
        case 23: return encoder.bytes(part);
        case 24: return encoder.begin_bytes(value);
        case 25: return encoder.begin_bytes(cbor::indefinite);
        case 26: return encoder.bytes_part(part);
        case 27: return encoder.begin_bytes_chunk(value % 9U);
        case 28: return encoder.end_bytes_chunk();
        case 29: return encoder.end_bytes();
        case 30: return encoder.text_chunk(text);
        case 31: return encoder.bytes_chunk(part);
        case 32: return finish(encoder, output);
        default:
            encoder.reset(cbor::span_sink(output));
            if (encoder.bytes_written() != 0) {
                std::abort();
            }
            return {};
    }
}

/** Exercises all encoder events with fixed output, fixed key workspace and strict limits. */
void check_encoder(cbor::bytes_view input) {
    if (input.empty() || input.size() > 1024) {
        return;
    }
    std::array<std::uint8_t, 4096> output{};
    std::array<std::uint8_t, 2048> keys{};
    cbor::encode_options options;
    options.profile = static_cast<cbor::encoding_profile>(input[0] % 3U);
    options.max_depth = 8;
    options.max_string_bytes = 512;
    options.max_output_bytes = output.size();
    cbor::bytes_encoder encoder(cbor::span_sink(output), options, cbor::encoding_workspace{keys});
    for (std::size_t index = 1; index < input.size(); index += 2) {
        const auto length = std::min<std::size_t>(8, input.size() - index);
        const auto part = input.subspan(index, length);
        const auto value = part.size() > 1 ? part[1] : std::uint8_t{0};
        const auto result = operation(encoder, input[index] % 34U, value, part, output);
        if (!result) {
            check_sticky(encoder, result.error());
            encoder.reset(cbor::span_sink(output));
        }
    }
    const auto result = finish(encoder, output);
    if (!result) {
        check_sticky(encoder, result.error());
    }
}
}  // namespace

/** LibFuzzer entry for encoder state transitions, failures, reset and deterministic output. */
// LibFuzzer requires this ABI spelling.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    check_encoder({data, size});
    return 0;
}
