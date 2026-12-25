// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull serializer (brief 4.6): equality with the complete output for
// buffer sizes 1, 2, 3, 7 and 4096, zero capacity, reuse for two objects,
// rebinding mid-way, failure persistence and the throwing overloads; and the
// direct writer over a caller's encoder.

#include <webcpp/data_formats/csv/codecs.hpp>
#include "../support/result.hpp"

#include <webcpp/data_formats/csv.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {
namespace model {

struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct reading {
    std::string station;
    double celsius{};
    bool valid{};
};
BOOST_DESCRIBE_STRUCT(reading, (), (station, celsius, valid))

}  // namespace model
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace {

using model::file_entry;
using files = std::vector<file_entry>;

/** Drain a bound serializer with one buffer size. */
std::string drain(csv::serializer& sr, std::size_t chunk, error_code& ec) {
    std::string out;
    std::vector<char> buffer(chunk);
    while (!sr.done()) {
        auto const part = sr.read(buffer.data(), buffer.size(), ec);
        if (ec) {
            return out;
        }
        BOOST_TEST(!part.empty() || sr.done());
        out.append(part);
    }
    return out;
}

files sample() {
    files f{
        {.name = "demo", .size = 42},      {.name = "a,b", .size = 1},
        {.name = "say \"hi\"", .size = 2}, {.name = "line\r\nbreak", .size = 3},
        {.name = "", .size = 4},
    };
    // A field longer than the largest buffer, and longer than the packet's inline storage.
    f.push_back({.name = std::string(5000, 'x'), .size = 5});
    return f;
}

template <class T>
void same_for_every_buffer(T const& value, csv::write_options const& o = {}) {
    error_code ec;
    auto const whole =
        test_support::take(webcpp::codecs::encode(csv::format{.write = o}, value), ec);
    BOOST_TEST(!ec);
    for (std::size_t const chunk : {1U, 2U, 3U, 7U, 4096U}) {
        csv::serializer sr;
        sr.reset(&value, o);
        BOOST_TEST_EQ(drain(sr, chunk, ec), whole);
        BOOST_TEST(!ec);
        // After completion a read succeeds with nothing.
        std::array<char, 1> one{};
        BOOST_TEST(sr.read(one.data(), one.size(), ec).empty());
        BOOST_TEST(!ec);
    }
}

void buffer_sizes() {
    same_for_every_buffer(file_entry{.name = "demo", .size = 42});
    same_for_every_buffer(sample());
    same_for_every_buffer(files{});
    std::vector<std::vector<std::string>> const rows{{"h1", "h2"}, {"\"", ""}, {"", ""}};
    same_for_every_buffer(rows);
    csv::write_options o;
    o.encoding.dialect.header = csv::header_row::absent;
    o.encoding.dialect.breaks = csv::line_breaks::crlf_or_lf;
    o.encoding.terminator = csv::line_break::lf;
    o.encoding.quoting = csv::quoting::all;
    o.booleans = {.true_text = "1", .false_text = "0"};
    std::vector<model::reading> const r{
        {.station = "north", .celsius = -1.5, .valid = true},
        {.station = "south", .celsius = 1e21, .valid = false},
    };
    same_for_every_buffer(r, o);
    error_code ec;
    BOOST_TEST_EQ(test_support::take(webcpp::codecs::encode(csv::format{.write = o}, r), ec),
                  "\"north\",\"-1.5\",\"1\"\n\"south\",\"1e+21\",\"0\"\n");
}

void zero_capacity_and_unbound() {
    csv::serializer sr;
    error_code ec;
    std::array<char, 8> buffer{};
    // Before any reset.
    BOOST_TEST(sr.read(buffer.data(), buffer.size(), ec).empty());
    BOOST_TEST(ec == csv::errc::invalid_state);
    file_entry const e{.name = "demo", .size = 42};
    sr.reset(&e);
    BOOST_TEST(sr.read(buffer.data(), 0, ec).empty());
    BOOST_TEST(ec == csv::errc::insufficient_buffer);
    // No progress was lost: the whole output follows.
    BOOST_TEST_EQ(drain(sr, 5, ec), "name,length\r\ndemo,42\r\n");
    BOOST_TEST(!ec);
    // The byte overload.
    std::array<std::byte, 64> bytes{};
    sr.reset(&e);
    auto const got = sr.read(std::span<std::byte>(bytes), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(sr.done());
    BOOST_TEST_EQ(std::string_view(reinterpret_cast<char const*>(got.data()), got.size()),
                  "name,length\r\ndemo,42\r\n");
}

void reuse_and_rebind() {
    files const a{{.name = "a", .size = 1}};
    files const b{{.name = "b", .size = 2}, {.name = "c", .size = 3}};
    csv::serializer sr;
    error_code ec;
    sr.reset(&a);
    BOOST_TEST_EQ(drain(sr, 3, ec), "name,length\r\na,1\r\n");
    sr.reset(&b);
    BOOST_TEST_EQ(drain(sr, 3, ec), "name,length\r\nb,2\r\nc,3\r\n");
    // Rebinding mid-way abandons the first output.
    sr.reset(&a);
    std::array<char, 4> buffer{};
    BOOST_TEST_EQ(sr.read(buffer.data(), buffer.size(), ec), "name");
    sr.reset(&b);
    BOOST_TEST_EQ(drain(sr, 4, ec), "name,length\r\nb,2\r\nc,3\r\n");
    // A different type through the same serializer.
    file_entry const one{.name = "x", .size = 9};
    sr.reset(&one);
    BOOST_TEST_EQ(drain(sr, 1, ec), "name,length\r\nx,9\r\n");
}

void failure_persists() {
    files const bad{{.name = "ok", .size = 1}, {.name = "\xFF", .size = 2}};
    csv::serializer sr;
    sr.reset(&bad);
    error_code ec;
    auto const before = drain(sr, 2, ec);
    BOOST_TEST(ec == csv::errc::invalid_utf8);
    BOOST_TEST(!sr.done());
    // Bytes before the failure were produced, and must be discarded.
    BOOST_TEST(before.starts_with("name,length\r\n"));
    std::array<char, 16> buffer{};
    BOOST_TEST(sr.read(buffer.data(), buffer.size(), ec).empty());
    BOOST_TEST(ec == csv::errc::invalid_utf8);
    // A reset clears the failure.
    files const good{{.name = "ok", .size = 1}};
    sr.reset(&good);
    BOOST_TEST_EQ(drain(sr, 16, ec), "name,length\r\nok,1\r\n");
    BOOST_TEST(!ec);
    // A budget refusal and invalid spellings fail the same way.
    csv::write_options tight;
    tight.encoding.limits.max_input_bytes = 10;
    sr.reset(&good, tight);
    static_cast<void>(drain(sr, 64, ec));
    BOOST_TEST(ec == csv::errc::output_limit_exceeded);
    csv::write_options odd;
    odd.booleans = {.true_text = "y", .false_text = "y"};
    sr.reset(&good, odd);
    static_cast<void>(drain(sr, 64, ec));
    BOOST_TEST(ec == csv::errc::invalid_argument);
    // Owning Codecs output publishes no partial result.
    auto const refused = webcpp::codecs::encode(csv::format(), bad);
    BOOST_TEST(!refused && refused.error() == csv::errc::invalid_utf8);
}

void deferred_fields() {
    // A borrowing sink may wait until the complete write has returned.
    webcpp::wire::packet packet;
    csv::encoder out(webcpp::wire::packet_sink{&packet});
    std::vector<std::array<std::int32_t, 2>> const rows{{11, 22}, {33, 44}};
    if (!BOOST_TEST(csv::adapters::write(out, rows))) {
        return;
    }
    std::string text(packet.position(), '#');
    BOOST_TEST_EQ(packet.copy_into(std::as_writable_bytes(std::span(text))), text.size());
    BOOST_TEST_EQ(text, "11,22\r\n33,44\r\n");

    out.reset();
    model::reading const measurement{.station = "a,b", .celsius = 2.5, .valid = true};
    std::string yes("present");
    if (!BOOST_TEST(
            csv::adapters::write(out, measurement, {.true_text = yes, .false_text = "no"}))) {
        return;
    }
    yes.front() = 'x';
    text.resize(static_cast<std::size_t>(out.bytes_written()));
    BOOST_TEST_EQ(packet.copy_into(std::as_writable_bytes(std::span(text))), text.size());
    BOOST_TEST_EQ(text, "\"a,b\",2.5,present\r\n");
}

void direct_writer() {
    // The same structural writer over a caller's encoder and sink.
    auto const value = sample();
    error_code ec;
    auto const whole = test_support::take(webcpp::codecs::encode(csv::format(), value), ec);
    std::string text;
    csv::string_sink sink(text);
    csv::encoder out(sink, csv::encode_options{.dialect = csv::table_dialect});
    BOOST_TEST(csv::adapters::write(out, value).has_value());
    BOOST_TEST(out.done());
    BOOST_TEST_EQ(text, whole);
    // A second table is refused by the encoder, which keeps the failure.
    BOOST_TEST(csv::adapters::write(out, value).error() == csv::errc::invalid_state);
    // A span sink that is too small fails without writing past it.
    std::array<std::byte, 8> small{};
    webcpp::wire::span_sink span(small);
    csv::encoder tight(span, csv::encode_options{.dialect = csv::table_dialect});
    BOOST_TEST(csv::adapters::write(tight, value).error() ==
               webcpp::wire::errc::insufficient_buffer);
}

#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
void throwing() {
    files const bad{{.name = "\xFF", .size = 1}};
    csv::serializer sr;
    sr.reset(&bad);
    std::array<char, 64> buffer{};
    BOOST_TEST_THROWS(static_cast<void>(sr.read(buffer.data(), buffer.size())),
                      boost::system::system_error);
    files const good{{.name = "g", .size = 1}};
    sr.reset(&good);
    // The array overload reads with the array's extent.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload under test takes an array
    char array[64];
    BOOST_TEST_EQ(sr.read(array), "name,length\r\ng,1\r\n");
    BOOST_TEST(sr.done());
}
#endif

}  // namespace

int main() {
    buffer_sizes();
    zero_capacity_and_unbound();
    reuse_and_rebind();
    failure_persists();
    deferred_fields();
    direct_writer();
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    throwing();
#endif
    return boost::report_errors();
}
