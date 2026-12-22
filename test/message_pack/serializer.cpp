// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull serializer: equality with the complete push output for buffer
// sizes 1, 2, 3, 7 and 4096, zero capacity, reads before binding and after
// completion, reuse for two objects, failure persistence until reset, the
// deterministic profile and the throwing reads.

#include <webcpp/data_formats/message_pack/codecs.hpp>
#include "../support/result.hpp"

#include "support/common.hpp"
#include "support/model.hpp"

#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace test;
namespace adapters = mp::adapters;
using model::file_entry;
using model::manifest;

struct record {
    std::string title;
    std::vector<std::byte> blob;
    std::vector<double> samples;
    mp::timestamp at;
    std::map<std::int64_t, std::string> labels;
    bool operator==(record const&) const = default;
};
BOOST_DESCRIBE_STRUCT(record, (), (title, blob, samples, at, labels))

/** A record whose strings exceed the packet's inline storage and are borrowed. */
record large() {
    record r;
    r.title = std::string(300, 't');
    for (int i = 0; i < 70000; ++i) {
        r.blob.push_back(static_cast<std::byte>(i * 7));
    }
    r.samples = {0.5, -0.0, 1e300};
    r.at = {.seconds = 1514862245, .nanoseconds = 678901234};
    r.labels = {{-1, std::string(40, 'm')}, {1, "one"}, {70000, ""}};
    return r;
}

/** The complete output written straight through the encoder. */
template <class T>
bytes pushed(T const& value, mp::encode_options const& options = {}) {
    bytes out;
    mp::encoder writer(mp::append_sink<bytes>(out), options);
    BOOST_TEST(adapters::write(writer, value).has_value());
    BOOST_TEST(writer.finish().has_value());
    return out;
}

/** Read everything with a fixed buffer size. */
template <class T>
bytes pulled(mp::serializer& sr, T const& value, std::size_t size,
             mp::encode_options const& options = {}) {
    sr.reset(&value, options);
    std::vector<std::byte> buffer(size);
    bytes out;
    error_code ec;
    while (!sr.done()) {
        auto const chunk = sr.read(std::span<std::byte>(buffer), ec);
        if (!BOOST_TEST(!ec)) {
            break;
        }
        BOOST_TEST(!chunk.empty() || sr.done());
        out.insert(out.end(), chunk.begin(), chunk.end());
    }
    return out;
}

void buffer_sizes() {
    auto const value = large();
    auto const expected = pushed(value);
    mp::serializer sr;
    for (std::size_t const size : {1u, 2u, 3u, 7u, 4096u}) {
        auto const out = pulled(sr, value, size);
        BOOST_TEST(out == expected);
    }
    // Check the complete Codecs output and the fixture bytes.
    error_code ec;
    BOOST_TEST(test_support::take(webcpp::codecs::encode(mp::formats::message_pack_t(), value),
                                  ec) == expected);
    BOOST_TEST(!ec);
    for (std::size_t const size : {1u, 2u, 3u, 7u, 4096u}) {
        BOOST_TEST_EQ(hex_of(pulled(sr, model::demo_manifest, size)),
                      hex_of(hex(model::manifest_hex)));
    }

    // A large value reads back.
    record back{};
    ec = webcpp::codecs::decode_into(mp::formats::message_pack_t(), mp::byte_view(expected), back)
             .error();
    BOOST_TEST(!ec);
    BOOST_TEST(back.title == value.title && back.blob == value.blob && back.at == value.at &&
               back.labels == value.labels);
}

void capacity_and_state() {
    mp::serializer sr;
    std::array<std::byte, 8> buffer{};
    error_code ec;
    // Nothing is bound yet.
    auto chunk = sr.read(std::span<std::byte>(buffer), ec);
    BOOST_TEST(ec == mp::errc::invalid_state);
    BOOST_TEST(chunk.empty());
    BOOST_TEST(!sr.done());

    // Zero capacity reports insufficient_buffer and makes no progress.
    sr.reset(&model::demo_entry);
    chunk = sr.read(std::span<std::byte>(), ec);
    BOOST_TEST(ec == mp::errc::insufficient_buffer);
    BOOST_TEST(chunk.empty());
    bytes out;
    while (!sr.done()) {
        chunk = sr.read(std::span<std::byte>(buffer), ec);
        if (!BOOST_TEST(!ec)) {
            break;
        }
        out.insert(out.end(), chunk.begin(), chunk.end());
    }
    BOOST_TEST_EQ(hex_of(out), hex_of(hex(model::file_entry_hex)));

    // After completion reads succeed with nothing.
    chunk = sr.read(std::span<std::byte>(buffer), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(chunk.empty());
    BOOST_TEST(sr.done());

    // Characters, a character array, and a null pointer with capacity.
    sr.reset(&model::demo_entry);
    // The overload under test takes a character array.
    char chars[64];  // NOLINT(modernize-avoid-c-arrays)
    auto const text = sr.read(chars, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(hex_of(mp::as_bytes(text)), hex_of(hex(model::file_entry_hex)));
    sr.reset(&model::demo_entry);
    (void)sr.read(nullptr, 4, ec);
    BOOST_TEST(ec == mp::errc::insufficient_buffer || ec == mp::errc::invalid_state);

    // A buffer of exactly the encoded size receives every byte; steps that
    // write nothing, such as the end of the map, may still need one more read.
    sr.reset(&model::demo_entry);
    std::array<std::byte, 19> exact{};
    chunk = sr.read(std::span<std::byte>(exact), ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(chunk.size(), exact.size());
    if (!sr.done()) {
        chunk = sr.read(std::span<std::byte>(buffer), ec);
        BOOST_TEST(!ec);
        BOOST_TEST(chunk.empty());
    }
    BOOST_TEST(sr.done());

    // A null source unbinds.
    sr.reset(static_cast<file_entry const*>(nullptr));
    (void)sr.read(std::span<std::byte>(buffer), ec);
    BOOST_TEST(ec == mp::errc::invalid_state);
}

void reuse() {
    mp::serializer sr;
    // Abandon the first output halfway, then serialize two objects in turn.
    sr.reset(&model::demo_manifest);
    std::array<std::byte, 5> small{};
    error_code ec;
    (void)sr.read(std::span<std::byte>(small), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(!sr.done());
    BOOST_TEST_EQ(hex_of(pulled(sr, model::demo_entry, 3)), hex_of(hex(model::file_entry_hex)));
    file_entry const other{.name = "second", .size = 7};
    BOOST_TEST(pulled(sr, other, 2) == pushed(other));
    BOOST_TEST_EQ(hex_of(pulled(sr, model::demo_manifest, 7)), hex_of(hex(model::manifest_hex)));
}

void failures() {
    mp::serializer sr;
    std::array<std::byte, 4> buffer{};
    error_code ec;
    // The failing str comes after some bytes were produced.
    std::vector<std::string> const texts{"fine", "not \xff utf-8", "after"};
    sr.reset(&texts);
    bytes out;
    for (int i = 0; i < 10 && !ec; ++i) {
        auto const chunk = sr.read(std::span<std::byte>(buffer), ec);
        out.insert(out.end(), chunk.begin(), chunk.end());
    }
    BOOST_TEST(ec == mp::errc::invalid_utf8);
    BOOST_TEST(!out.empty());
    // The failure persists until reset.
    auto chunk = sr.read(std::span<std::byte>(buffer), ec);
    BOOST_TEST(ec == mp::errc::invalid_utf8);
    BOOST_TEST(chunk.empty());
    BOOST_TEST(!sr.done());
    // The opaque policy writes the same value.
    mp::basic_serializer<mp::text_policy::opaque> raw;
    raw.reset(&texts);
    bytes all;
    while (!raw.done()) {
        chunk = raw.read(std::span<std::byte>(buffer), ec);
        if (!BOOST_TEST(!ec)) {
            break;
        }
        all.insert(all.end(), chunk.begin(), chunk.end());
    }
    BOOST_TEST_EQ(hex_of(all), "93a466696e65ab6e6f7420ff207574662d38a56166746572");
    // After reset the serializer works again.
    BOOST_TEST(pulled(sr, model::demo_entry, 4) == hex(model::file_entry_hex));

    // An output budget is enforced before the bytes are produced.
    mp::encode_options tight{};
    tight.max_output_bytes = 8;
    sr.reset(&model::demo_entry, tight);
    out.clear();
    for (int i = 0; i < 10 && !ec; ++i) {
        chunk = sr.read(std::span<std::byte>(buffer), ec);
        out.insert(out.end(), chunk.begin(), chunk.end());
    }
    BOOST_TEST(ec == mp::errc::output_limit_exceeded);
    BOOST_TEST(out.size() <= 8);
    auto const refused =
        webcpp::codecs::encode(mp::formats::message_pack_t{.writing = tight}, model::demo_entry);
    BOOST_TEST(!refused && refused.error() == webcpp::codecs::error::input_too_long);

    // The depth budget too.
    std::vector<std::vector<std::vector<int>>> const deep{{{1}}};
    mp::encode_options shallow{};
    shallow.max_depth = 2;
    auto const depth =
        webcpp::codecs::encode(mp::formats::message_pack_t{.writing = shallow}, deep);
    BOOST_TEST(!depth && depth.error() == mp::errc::depth_limit_exceeded);

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
    // The throwing overload under test takes a character array.
    char chars[4];  // NOLINT(modernize-avoid-c-arrays)
    sr.reset(&texts);
    bool raised = false;
    try {
        for (int i = 0; i < 10; ++i) {
            (void)sr.read(chars);
        }
    } catch (boost::system::system_error const& e) {
        raised = e.code() == mp::errc::invalid_utf8;
    }
    BOOST_TEST(raised);
    sr.reset(&model::demo_entry);
    std::string text;
    while (!sr.done()) {
        text += sr.read(chars, sizeof chars);
    }
    BOOST_TEST_EQ(hex_of(mp::as_bytes(text)), hex_of(hex(model::file_entry_hex)));
#endif
}

void deterministic() {
    mp::encode_options options{};
    options.profile = mp::encoding_profile::deterministic;
    manifest m{
        .files = {{.name = "b", .size = 1}},
        .tags = {{"zz", "1"}, {"y", "2"}, {"xxx", "3"}},
    };
    auto const expected = pushed(m, options);
    mp::serializer sr;
    for (std::size_t const size : {1u, 2u, 3u, 7u, 4096u}) {
        BOOST_TEST(pulled(sr, m, size, options) == expected);
    }
    BOOST_TEST_EQ(hex_of(expected),
                  "82a47461677383a179a132a27a7aa131a3787878a133a566696c65739182a46e616d65a162a66c65"
                  "6e67746801");
}

}  // namespace

int main() {
    buffer_sizes();
    capacity_and_state();
    reuse();
    failures();
    deterministic();
    return boost::report_errors();
}
