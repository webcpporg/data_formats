// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>

namespace {
namespace cbor = webcpp::data_formats::cbor;

/** Checks physical locations for every semantic/profile outcome under bounded work. */
cbor::result<void> checked(cbor::bytes_view input, cbor::validation_options validation) {
    cbor::read_options options;
    options.max_input_bytes = 16384;
    options.max_string_bytes = 16384;
    options.max_items = 16384;
    auto result = cbor::views::validate(input, options, validation);
    if (!result) {
        const auto& error = result.error();
        if (error.offset.value_or(0) > input.size() ||
            error.item_offset.value_or(0) > input.size()) {
            std::abort();
        }
    }
    return result;
}

/** Encodes only the wrapper framing, independently of the production encoder. */
std::vector<std::uint8_t> embedded(cbor::bytes_view input, bool fragmented) {
    std::vector<std::uint8_t> bytes{0xd8, 0x18};
    if (!fragmented) {
        bytes.push_back(0x59);
        bytes.push_back(static_cast<std::uint8_t>(input.size() >> 8U));
        bytes.push_back(static_cast<std::uint8_t>(input.size() & 255U));
        bytes.insert(bytes.end(), input.begin(), input.end());
        return bytes;
    }
    bytes.push_back(0x5f);
    for (std::size_t position = 0; position < input.size();) {
        const auto length = std::min<std::size_t>(7, input.size() - position);
        bytes.push_back(0x40);
        bytes.push_back(static_cast<std::uint8_t>(0x40U + length));
        for (std::size_t index = 0; index < length; ++index) {
            bytes.push_back(input[position++]);
        }
    }
    bytes.push_back(0xff);
    return bytes;
}

/** Tag-24 wrapping preserves validity unless the additional framing exhausts a resource. */
void equivalent(cbor::result<void> const& original, cbor::result<void> const& wrapped) {
    if (original.has_value() == wrapped.has_value()) {
        return;
    }
    const auto& rejected = original ? wrapped.error() : original.error();
    if (rejected.stage != cbor::error_stage::resource) {
        std::abort();
    }
}

/** Exercises embedded projections, duplicate policies and deterministic profiles. */
void check_semantics(cbor::bytes_view input) {
    if (input.size() > 1024) {
        return;
    }
    cbor::validation_options validation;
    validation.known_tags = true;
    const auto original = checked(input, validation);
    const auto definite = embedded(input, false);
    const auto fragmented = embedded(input, true);
    const auto nested = embedded(fragmented, true);
    equivalent(original, checked(definite, validation));
    equivalent(original, checked(fragmented, validation));
    equivalent(original, checked(nested, validation));
    for (auto const keys : {cbor::key_equivalence::text, cbor::key_equivalence::encoded}) {
        validation.unique_keys = keys;
        static_cast<void>(checked(input, validation));
        static_cast<void>(checked(nested, validation));
    }
    validation.unique_keys = cbor::key_equivalence::none;
    for (auto const profile : {
             cbor::encoding_profile::rfc8949_core_deterministic,
             cbor::encoding_profile::rfc8949_length_first,
         }) {
        validation.profile = profile;
        static_cast<void>(checked(input, validation));
    }
}
}  // namespace

/** LibFuzzer entry for bounded semantic, embedded and profile validation. */
// LibFuzzer requires this ABI spelling.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    check_semantics({data, size});
    return 0;
}
