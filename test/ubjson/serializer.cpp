// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull serializer: equality with the complete output written by the
// push encoder for buffer sizes 1, 2, 3, 7 and 4096; zero capacity; an
// unbound serializer; reuse for two objects; persistent failures; budgets.

#include <webcpp/data_formats/ubjson/codecs.hpp>
#include "../support/result.hpp"

#include "model.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace test;
using model::file_entry;
using model::manifest;
namespace wire = webcpp::wire;

struct blob {
    std::string name;
    std::vector<std::byte> data;
    std::vector<double> samples;
};
BOOST_DESCRIBE_STRUCT(blob, (), (name, data, samples))

blob make_blob() {
    blob b;
    b.name = std::string(300, 'x') + "\xe2\x82\xac";
    for (int i = 0; i < 1000; ++i) {
        b.data.push_back(static_cast<std::byte>(i * 7));
    }
    for (int i = 0; i < 20; ++i) {
        b.samples.push_back(i / 4.0);
    }
    return b;
}

/** The same bytes written by hand with the push encoder, independently of the traversal. */
std::string expected_blob(blob const& b) {
    std::string out;
    ub::encoder<ub::append_sink<std::string>> e{ub::append_sink<std::string>(out)};
    BOOST_TEST(e.begin_object({3, ub::marker::none}));
    BOOST_TEST(e.key("name"));
    BOOST_TEST(e.string(b.name));
    BOOST_TEST(e.key("data"));
    BOOST_TEST(e.uint8_array(b.data));
    BOOST_TEST(e.key("samples"));
    BOOST_TEST(e.begin_array({b.samples.size(), ub::marker::none}));
    for (double const d : b.samples) {
        BOOST_TEST(e.float64(d));
    }
    BOOST_TEST(e.end_array());
    BOOST_TEST(e.end_object());
    BOOST_TEST(e.done());
    return out;
}

std::string drain(ub::serializer& sr, std::size_t chunk, code& ec) {
    std::string out;
    std::vector<char> buffer(chunk);
    while (!sr.done()) {
        auto const part = sr.read(buffer.data(), buffer.size(), ec);
        if (ec) {
            break;
        }
        out.append(part);
    }
    return out;
}

void buffer_sizes() {
    auto const b = make_blob();
    auto const want = expected_blob(b);
    BOOST_TEST(want.size() > 1400);
    code ec;
    BOOST_TEST(test_support::take(
                   webcpp::codecs::encode(ub::format(), b, webcpp::codecs::tokens::return_string),
                   ec) == want);
    BOOST_TEST(!ec);
    ub::serializer sr;
    for (std::size_t const chunk : {1u, 2u, 3u, 7u, 4096u}) {
        sr.reset(&b);
        BOOST_TEST(!sr.done());
        auto const got = drain(sr, chunk, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(got == want);
    }
    // The fixed file entry, in every chunk size up to its length.
    file_entry const entry{.name = "demo", .size = 42};
    auto const expected_entry = hex(entry_hex);
    auto const entry_bytes = ub::as_text(expected_entry);
    for (std::size_t chunk = 1; chunk <= entry_bytes.size() + 1; ++chunk) {
        sr.reset(&entry);
        BOOST_TEST(drain(sr, chunk, ec) == entry_bytes);
        BOOST_TEST(!ec);
    }
}

struct big_numbers {
    std::uint64_t top{};
    std::uint64_t half{};
};
BOOST_DESCRIBE_STRUCT(big_numbers, (), (top, half))

void transient_spellings() {
    // An unsigned value above the int64 range is H with its decimal spelling,
    // formatted in the encoder's own frame: the packet must copy it, never
    // borrow it, or one-byte reads would deliver expired storage.
    // The parentheses keep windows.h's max macro out.
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    big_numbers const v{.top = (std::numeric_limits<std::uint64_t>::max)(), .half = 1ULL << 63U};
    std::string const want =
        "7b 23 55 02 55 03 74 6f 70 48 55 14 31 38 34 34 36 37 34 34 30 37 33 37 30 39 35 35 31 "
        "36 31 35 55 04 68 61 6c 66 48 55 13 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 "
        "30 38";
    code ec;
    BOOST_TEST_EQ(
        to_hex(ub::as_bytes(test_support::take(
            webcpp::codecs::encode(ub::format(), v, webcpp::codecs::tokens::return_string), ec))),
        want);
    ub::serializer sr;
    for (std::size_t const chunk : {1u, 3u, 64u}) {
        sr.reset(&v);
        BOOST_TEST_EQ(to_hex(ub::as_bytes(drain(sr, chunk, ec))), want);
        BOOST_TEST(!ec);
    }
}

void exact_capacity() {
    // A counted root ends without a byte: after its last byte one more read
    // completes it and returns nothing.
    file_entry const entry{.name = "demo", .size = 42};
    code ec;
    auto const whole = test_support::take(
        webcpp::codecs::encode(ub::format(), entry, webcpp::codecs::tokens::return_string), ec);
    ub::serializer sr;
    sr.reset(&entry);
    std::vector<char> buffer(whole.size());
    auto const first = sr.read(buffer.data(), buffer.size(), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(first == whole);
    BOOST_TEST(!sr.done());
    // The read overload for a character array is under test.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    char one[1];
    BOOST_TEST(sr.read(one, ec).empty());
    BOOST_TEST(!ec);
    BOOST_TEST(sr.done());
    // After completion reads succeed and return nothing.
    BOOST_TEST(sr.read(one, ec).empty());
    BOOST_TEST(!ec);
}

void zero_capacity_and_unbound() {
    ub::serializer sr;
    code ec;
    // The read overload for a character array is under test.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    char none[1];
    BOOST_TEST(sr.read(none, ec).empty());
    BOOST_TEST(ec == ub::errc::invalid_state);
    file_entry const entry{.name = "demo", .size = 42};
    sr.reset(&entry);
    BOOST_TEST(sr.read(none, 0, ec).empty());
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    // No progress was made: the whole output follows.
    auto const complete = drain(sr, 5, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(to_hex(ub::as_bytes(complete)), entry_hex);
    sr.reset(static_cast<file_entry const*>(nullptr));
    BOOST_TEST(sr.read(none, ec).empty());
    BOOST_TEST(ec == ub::errc::invalid_state);
}

void reuse() {
    ub::serializer sr;
    code ec;
    manifest const first{
        .files = {{.name = "a", .size = 1}, {.name = "b", .size = 2}},
        .tags = {{"k", "v"}},
    };
    file_entry const second{.name = "z", .size = 300};
    sr.reset(&first);
    auto const a = drain(sr, 3, ec);
    BOOST_TEST(!ec);
    sr.reset(&second);
    auto const b = drain(sr, 2, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(
        a == test_support::take(
                 webcpp::codecs::encode(ub::format(), first, webcpp::codecs::tokens::return_string),
                 ec));
    BOOST_TEST(b ==
               test_support::take(webcpp::codecs::encode(ub::format(), second,
                                                         webcpp::codecs::tokens::return_string),
                                  ec));
    // Abandoning a half-read root and starting again gives the whole root.
    sr.reset(&first);
    // The read overload for a character array is under test.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    char part[4];
    (void)sr.read(part, ec);
    sr.reset(&first);
    BOOST_TEST(drain(sr, 7, ec) == a);
}

void persistent_failures() {
    // Invalid UTF-8 in the second entry fails after the first entry's bytes.
    std::vector<file_entry> const bad{{.name = "ok", .size = 1}, {.name = "\xc3", .size = 2}};
    ub::serializer sr;
    sr.reset(&bad);
    code ec;
    std::string got;
    // The read overload for a character array is under test.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    char buffer[3];
    for (int i = 0; i < 100 && !ec; ++i) {
        got.append(sr.read(buffer, ec));
    }
    BOOST_TEST(ec == ub::errc::invalid_utf8);
    BOOST_TEST(!got.empty());
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == ub::errc::invalid_utf8);
    BOOST_TEST(!sr.done());
    // Owning Codecs output publishes no partial result.
    auto const refused =
        webcpp::codecs::encode(ub::format(), bad, webcpp::codecs::tokens::return_string);
    BOOST_TEST(!refused && refused.error() == ub::errc::invalid_utf8);
    // reset clears the failure.
    std::vector<file_entry> const good{{.name = "ok", .size = 1}};
    sr.reset(&good);
    auto const recovered = drain(sr, 1, ec);
    BOOST_TEST(!ec);
    auto const encoded =
        webcpp::codecs::encode(ub::format(), good, webcpp::codecs::tokens::return_string);
    BOOST_TEST(encoded && *encoded == recovered);
    // The output budget is checked before writing a token.
    ub::encode_options tight;
    tight.max_output_size = 10;
    auto const b = make_blob();
    sr.reset(&b, tight);
    drain(sr, 4096, ec);
    BOOST_TEST(ec == ub::errc::output_limit_exceeded);
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == ub::errc::output_limit_exceeded);
    // The nesting budget.
    ub::encode_options flat;
    flat.max_depth = 1;
    manifest const m{.files = {{.name = "a", .size = 1}}, .tags = {}};
    auto const depth = webcpp::codecs::encode(ub::format{.output = flat}, m,
                                              webcpp::codecs::tokens::return_string);
    BOOST_TEST(!depth && depth.error() == ub::errc::depth_limit_exceeded);
}

#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
void throwing() {
    std::vector<file_entry> const bad{{.name = "\xff", .size = 1}};
    ub::serializer sr;
    sr.reset(&bad);
    // The read overload for a character array is under test.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    char buffer[64];
    BOOST_TEST_THROWS((void)sr.read(buffer), boost::system::system_error);
    BOOST_TEST_THROWS(
        (void)webcpp::codecs::encode(ub::format(), bad, webcpp::codecs::tokens::return_string)
            .value(),
        boost::system::system_error);
    file_entry const ok{.name = "x", .size = 1};
    sr.reset(&ok);
    std::string out;
    while (!sr.done()) {
        out.append(sr.read(buffer, sizeof buffer));
    }
    BOOST_TEST(
        out ==
        webcpp::codecs::encode(ub::format(), ok, webcpp::codecs::tokens::return_string).value());
}
#endif

}  // namespace

int main() {
    buffer_sizes();
    transient_spellings();
    exact_capacity();
    zero_capacity_and_unbound();
    reuse();
    persistent_failures();
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    throwing();
#endif
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
