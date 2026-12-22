// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared application model of the Wire tests: a renamed file entry and a
// nested manifest, plus small helpers for literal bytes.

#ifndef WEBCPP_DATA_FORMATS_CBOR_TEST_WIRE_MODEL_HPP
#define WEBCPP_DATA_FORMATS_CBOR_TEST_WIRE_MODEL_HPP

#include <webcpp/data_formats/cbor/adapters/wire.hpp>

#include <boost/describe.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace model {

struct file_entry {
    std::string name{};
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files{};
    std::unordered_map<std::string, std::string> tags{};
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace model

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace wire_test {

/** Bytes from space-separated hexadecimal pairs. */
inline std::vector<std::uint8_t> hex(std::string_view text) {
    std::vector<std::uint8_t> out;
    auto const digit = [](char c) -> unsigned {
        if (c >= '0' && c <= '9') {
            return static_cast<unsigned>(c - '0');
        }
        return static_cast<unsigned>(c - 'a' + 10);
    };
    for (std::size_t i = 0; i + 1 < text.size();) {
        if (text[i] == ' ') {
            ++i;
            continue;
        }
        out.push_back(static_cast<std::uint8_t>((digit(text[i]) << 4U) | digit(text[i + 1])));
        i += 2;
    }
    return out;
}

/** The sample manifest. */
inline model::manifest sample_manifest() {
    return {
        .files = {{.name = "demo", .size = 42}, {.name = "x", .size = 7}},
        .tags = {{"k", "v"}},
    };
}

/** The sample manifest under both deterministic profiles: "tags" precedes "files". */
inline constexpr std::string_view manifest_deterministic =
    "a2 64 74 61 67 73 a1 61 6b 61 76 65 66 69 6c 65 73 82"
    " a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a"
    " a2 64 6e 61 6d 65 61 78 66 6c 65 6e 67 74 68 07";

/** The sample manifest in the general profile: declaration order. */
inline constexpr std::string_view manifest_general =
    "a2 65 66 69 6c 65 73 82"
    " a2 64 6e 61 6d 65 64 64 65 6d 6f 66 6c 65 6e 67 74 68 18 2a"
    " a2 64 6e 61 6d 65 61 78 66 6c 65 6e 67 74 68 07"
    " 64 74 61 67 73 a1 61 6b 61 76";

/** Encode with adapters::write into a span encoder; empty on failure. */
template <class T>
std::vector<std::uint8_t> encode(T const& value,
                                 webcpp::data_formats::cbor::encoding_profile profile,
                                 boost::system::error_code& ec) {
    namespace cbor = webcpp::data_formats::cbor;
    std::array<std::uint8_t, 4096> keys{};
    std::vector<std::uint8_t> out(1U << 16U);
    cbor::bytes_encoder encoder(cbor::span_sink(cbor::writable_bytes(out)), {.profile = profile},
                                {.key_bytes = cbor::writable_bytes(keys)});
    auto const written = cbor::adapters::write(encoder, value);
    if (!written) {
        ec = written.error().code;
        return {};
    }
    auto finished = encoder.finish();
    if (!finished) {
        ec = finished.error().code;
        return {};
    }
    ec.clear();
    out.resize(*finished);
    return out;
}

}  // namespace wire_test

#endif  // WEBCPP_DATA_FORMATS_CBOR_TEST_WIRE_MODEL_HPP
