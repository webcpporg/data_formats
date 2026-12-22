// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The CBOR pull serializer on the shared Wire engine: equality with the push
// writer at every buffer size and profile, reuse, sticky failures and
// borrowed payload.

#include <webcpp/data_formats/cbor/adapters/wire.hpp>

#include "wire_model.hpp"

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <forward_list>
#include <map>
#include <string>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;
using boost::system::error_code;
using wire_test::hex;

namespace {

constexpr std::array profiles{
    cbor::encoding_profile::general,
    cbor::encoding_profile::rfc8949_core_deterministic,
    cbor::encoding_profile::rfc8949_length_first,
};

/** Drain a serializer with a fixed buffer size; empty on failure. */
std::vector<std::uint8_t> drain(cbor::adapters::serializer& sr, std::size_t size, error_code& ec) {
    std::vector<std::uint8_t> out;
    std::vector<std::byte> buffer(size);
    while (!sr.done()) {
        auto const part = sr.read(buffer, ec);
        if (ec) {
            return {};
        }
        // Every read with a nonempty buffer makes progress until done.
        BOOST_TEST(!part.empty() || sr.done());
        for (auto const byte : part) {
            out.push_back(std::to_integer<std::uint8_t>(byte));
        }
    }
    return out;
}

template <class T>
void equals_push_writer(T const& value) {
    for (auto const profile : profiles) {
        error_code ec;
        auto const expected = wire_test::encode(value, profile, ec);
        BOOST_TEST(!ec);
        std::array<std::uint8_t, 4096> keys{};
        cbor::adapters::serializer sr;
        for (std::size_t const size : {1U, 2U, 3U, 7U, 4096U}) {
            sr.reset(&value, {
                                 .encoding = {.profile = profile},
                                 .workspace = {.key_bytes = cbor::writable_bytes(keys)},
                             });
            BOOST_TEST(!sr.done());
            BOOST_TEST(drain(sr, size, ec) == expected);
            BOOST_TEST(!ec);
            // Reads after completion succeed and produce nothing.
            std::array<std::byte, 4> spare{};
            BOOST_TEST(sr.read(spare, ec).empty());
            BOOST_TEST(!ec);
        }
    }
}

void buffer_sizes_and_profiles() {
    equals_push_writer(wire_test::sample_manifest());
    equals_push_writer(model::file_entry{.name = "demo", .size = 42});
    equals_push_writer(std::map<std::int64_t, std::string>{{24, "a"}, {-1, "b"}, {0, ""}});
    equals_push_writer(std::vector<double>{1.5, -0.0, 1e300});
    equals_push_writer(std::string(1000, 'x'));
    equals_push_writer(std::uint64_t{42});
    // The exact deterministic bytes of the shared manifest.
    std::array<std::uint8_t, 256> keys{};
    auto const value = wire_test::sample_manifest();
    cbor::adapters::serializer sr;
    sr.reset(&value,
             {
                 .encoding = {.profile = cbor::encoding_profile::rfc8949_core_deterministic},
                 .workspace = {.key_bytes = cbor::writable_bytes(keys)},
             });
    error_code ec;
    BOOST_TEST(drain(sr, 3, ec) == hex(wire_test::manifest_deterministic));
}

void unsized_sequences() {
    // A range without a size streams as an indefinite array in the general
    // profile and fails in the deterministic ones, like the push writer.
    std::forward_list<int> const values{1, 2};
    cbor::adapters::serializer sr;
    error_code ec;
    for (std::size_t const size : {1U, 2U, 3U, 7U, 4096U}) {
        sr.reset(&values);
        BOOST_TEST(drain(sr, size, ec) == hex("9f 01 02 ff"));
        BOOST_TEST(!ec);
    }
    std::array<std::uint8_t, 64> keys{};
    sr.reset(&values,
             {
                 .encoding = {.profile = cbor::encoding_profile::rfc8949_core_deterministic},
                 .workspace = {.key_bytes = cbor::writable_bytes(keys)},
             });
    BOOST_TEST(drain(sr, 7, ec).empty());
    BOOST_TEST(ec == cbor::errc::non_deterministic_encoding);
}

void reuse_for_two_objects() {
    cbor::adapters::serializer sr;
    error_code ec;
    model::file_entry const first{.name = "a", .size = 1};
    model::file_entry const second{.name = "bb", .size = 2};
    sr.reset(&first);
    BOOST_TEST(drain(sr, 2, ec) == wire_test::encode(first, {}, ec));
    sr.reset(&second);
    BOOST_TEST(drain(sr, 2, ec) == wire_test::encode(second, {}, ec));
    // Abandon a root midway and start again.
    std::array<std::byte, 3> buffer{};
    sr.reset(&first);
    BOOST_TEST_EQ(sr.read(buffer, ec).size(), 3U);
    sr.reset(&first);
    BOOST_TEST(drain(sr, 1, ec) == wire_test::encode(first, {}, ec));
}

void failures() {
    cbor::adapters::serializer sr;
    error_code ec;
    std::array<std::byte, 8> buffer{};
    // Unbound.
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == cbor::errc::invalid_state);
    // Zero capacity reports without progress.
    model::file_entry const entry{.name = "demo", .size = 42};
    sr.reset(&entry);
    BOOST_TEST(sr.read(std::span<std::byte>(), ec).empty());
    BOOST_TEST(ec == cbor::errc::output_too_small);
    BOOST_TEST(drain(sr, 4096, ec) == wire_test::encode(entry, {}, ec));
    // Invalid UTF-8 fails at its operation and persists until reset.
    model::file_entry const bad{.name = "\xff", .size = 1};
    sr.reset(&bad);
    drain(sr, 1, ec);
    BOOST_TEST(ec == cbor::errc::invalid_utf8);
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == cbor::errc::invalid_utf8);
    BOOST_TEST(!sr.done());
    // A deterministic profile without key storage.
    sr.reset(&entry, {.encoding = {.profile = cbor::encoding_profile::rfc8949_core_deterministic}});
    drain(sr, 7, ec);
    BOOST_TEST(ec == cbor::errc::workspace_too_small);
    // An output limit.
    sr.reset(&entry, {.encoding = {.max_output_bytes = 5}});
    drain(sr, 7, ec);
    BOOST_TEST(ec == cbor::errc::size_limit);
    // Reset clears the failure.
    sr.reset(&entry);
    BOOST_TEST(drain(sr, 7, ec) == wire_test::encode(entry, {}, ec));
    BOOST_TEST(!ec);
#ifndef WEBCPP_WIRE_NO_EXCEPTIONS
    sr.reset(&bad);
    std::array<char, 4> text{};
    bool thrown = false;
    try {
        while (!sr.done()) {
            (void)sr.read(text.data(), text.size());
        }
    } catch (boost::system::system_error const& error) {
        thrown = error.code() == cbor::errc::invalid_utf8;
    }
    BOOST_TEST(thrown);
#endif
}

void borrowed_payload() {
    // A long string is referenced, not copied: changing it before delivery is
    // visible in the output, which documents the stability requirement.
    std::string text(300, 'a');
    cbor::adapters::serializer sr;
    sr.reset(&text);
    std::array<std::byte, 3> head{};
    error_code ec;
    auto const first = sr.read(head, ec);
    BOOST_TEST_EQ(first.size(), 3U);
    BOOST_TEST(std::to_integer<unsigned>(first[0]) == 0x79U);
    text[0] = 'b';
    std::vector<std::byte> rest(400);
    auto const tail = sr.read(rest, ec);
    BOOST_TEST_EQ(tail.size(), 300U);
    BOOST_TEST(std::to_integer<char>(tail[0]) == 'b');
    BOOST_TEST(sr.done());
}

}  // namespace

int main() {
    buffer_sizes_and_profiles();
    unsized_sequences();
    reuse_for_two_objects();
    failures();
    borrowed_payload();
    return boost::report_errors();
}
