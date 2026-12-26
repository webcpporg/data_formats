// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include "../support/result.hpp"

#include <webcpp/data_formats/bencode/adapters.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <boost/container/flat_map.hpp>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace be = webcpp::data_formats::bencode;
namespace codecs = webcpp::codecs;
using boost::system::error_code;
using namespace std::string_literals;
using namespace std::string_view_literals;

namespace {
namespace model {
struct file {
    std::vector<std::string> path;
    std::uint8_t size{};
    bool operator==(file const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file, (), (path, size))

struct metadata {
    std::vector<file> files;
    unsigned piece_length{};
    bool operator==(metadata const&) const = default;
};
BOOST_DESCRIBE_STRUCT(metadata, (), (files, piece_length))

struct torrent {
    std::unordered_map<std::string, std::string> layers;
    metadata info;
    bool operator==(torrent const&) const = default;
};
BOOST_DESCRIBE_STRUCT(torrent, (), (layers, info))

// These unrelated application functions must never intercept the conversion.
void start(torrent&) = delete;
bool commit(torrent&, torrent&&, error_code&) = delete;
bool commit(std::vector<file>&, file&&, error_code&) = delete;
void decode_into(be::format const&, std::string_view const&, torrent&) = delete;

struct limits {
    std::int64_t low{};
    std::uint64_t high{};
    bool operator==(limits const&) const = default;
};
BOOST_DESCRIBE_STRUCT(limits, (), (low, high))

struct conflict {
    int first, second;
};
BOOST_DESCRIBE_STRUCT(conflict, (), (first, second))

struct recursive {
    std::vector<recursive> children;
};
BOOST_DESCRIBE_STRUCT(recursive, (), (children))

struct by_length {
    bool operator()(std::string const& x, std::string const& y) const {
        return x.size() < y.size();
    }
};
}  // namespace model
}  // namespace

template <>
inline constexpr std::string_view be::adapters::field_name<&model::file::size> = "length"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::metadata::piece_length> =
    "piece length"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::torrent::layers> =
    "piece layers"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::conflict::first> = "second"sv;

template <>
inline constexpr std::string_view be::adapters::field_name<&model::limits::low> = "k\0\xff"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::limits::high> = ""sv;

template <class T>
concept unsupported = !be::serializable<T> && !webcpp::codecs::encodable<T, be::format> &&
                      !requires(T& out) { webcpp::codecs::decode_into(be::format(), ""sv, out); };

static_assert(unsupported<model::conflict>);
static_assert(unsupported<std::vector<model::conflict>>);
static_assert(unsupported<std::map<int, std::string>>);
static_assert(unsupported<std::unordered_map<std::string, bool>>);
static_assert(unsupported<model::recursive>);
static_assert(unsupported<std::multimap<std::string, int>>);

namespace {

// Independent bytes exercise a renamed field that changes key order, empty
// containers, binary keys and a payload with both zero and high octets.
constexpr auto wire =
    "d4:infod5:filesl"
    "d6:lengthi42e4:pathl1:a3:b\0\xff"
    "ee"
    "d6:lengthi0e4:pathlee"
    "e12:piece lengthi16384ee"
    "12:piece layersd0:0:2:\0\xff"
    "1:x1:a1:y1:\xff"
    "1:zee"sv;

model::torrent sample() {
    model::torrent value;
    value.info.files = {{.path = {"a", "b\0\xff"s}, .size = 42}, {.path = {}, .size = 0}};
    value.info.piece_length = 16384;
    value.layers = {{"\xff", "z"}, {"a", "y"}, {"", ""}, {"\0\xff"s, "x"}};
    return value;
}

template <class T>
void round_trip(T const& expected, std::string_view bytes) {
    error_code ec;
    T direct{};
    T projected{};
    ec = webcpp::codecs::decode_into(be::format(), bytes, direct).error();
    BOOST_TEST(!ec && direct == expected);
    auto doc = be::views::parse_view(be::as_bytes(bytes));
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    be::adapters::project(doc->root(), projected, ec);
    BOOST_TEST(!ec && projected == expected);
    BOOST_TEST(test_support::take(webcpp::codecs::encode(be::format(), expected,
                                                         webcpp::codecs::tokens::return_string),
                                  ec) == bytes &&
               !ec);
}

void incremental() {
    auto const expected = sample();
    model::torrent value;
    be::parser_for<model::torrent> parser(be::parse_options(), &value);
    error_code ec;
    for (std::size_t pos = 0; pos <= wire.size(); ++pos) {
        parser.reset();
        std::string first(wire.substr(0, pos));
        auto n = parser.write_some(true, first.data(), first.size(), ec);
        if (!BOOST_TEST(!ec && n == pos)) {
            return;
        }
        first.assign(first.size(), '?');
        auto const rest = wire.substr(pos);
        n = parser.write_some(false, rest.data(), rest.size(), ec);
        if (!BOOST_TEST(!ec && n == rest.size() && parser.done() && value == expected)) {
            return;
        }
    }

    // Abandon a partial dynamic key, then reuse a single byte of input storage.
    parser.reset();
    auto const head = wire.substr(0, wire.find("\0\xff"sv, wire.find("piece layers")) + 1);
    parser.write_some(true, head.data(), head.size(), ec);
    BOOST_TEST(!ec && !parser.done());
    parser.reset();
    for (char const c : wire) {
        auto const n = parser.write_some(true, &c, 1, ec);
        if (!BOOST_TEST(!ec && n == 1)) {
            return;
        }
    }
    BOOST_TEST(parser.done() && value == expected);

    be::serializer writer;
    writer.reset(&expected);
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): read() takes the array's capacity from its type
    char buffer[1];
    std::string output;
    while (!writer.done() && output.size() <= wire.size()) {
        auto const part = writer.read(buffer, ec);
        if (!BOOST_TEST(!ec && part.size() == 1)) {
            return;
        }
        output.append(part);
    }
    BOOST_TEST(writer.done() && output == wire);
}

void codec() {
    be::format fmt;
    auto const value = sample();
    BOOST_TEST_EQ(codecs::encoded_size(fmt, value), wire.size());
    auto bytes = codecs::encode(fmt, value);
    if (!BOOST_TEST(bytes.has_value())) {
        return;
    }
    BOOST_TEST(be::as_text(std::as_bytes(std::span(*bytes))) == wire);
    auto copy = codecs::decode<model::torrent>(fmt, *bytes);
    BOOST_TEST(copy && *copy == value);

    // Root, info, files and file fit. The path array needs one more frame.
    fmt.limits.max_depth = 4;
    auto const denied = codecs::decode<model::torrent>(fmt, *bytes);
    BOOST_TEST(!denied && denied.error() == be::errc::depth_limit_exceeded);
    auto const output = codecs::encode(fmt, value);
    BOOST_TEST(!output && output.error() == be::errc::depth_limit_exceeded);
}

void errors() {
    error_code ec;
    auto value = sample();
    auto const saved = value;
    for (auto const bad : {
             "d5:fileslee"sv,
             "d5:filesle12:piece_lengthi1ee"sv,
             "d5:filesld6:lengthi256e4:pathleee12:piece lengthi1ee"sv,
             "d5:filesld6:lengthi1e4:pathli1eeee12:piece lengthi1ee"sv,
         }) {
        auto const bytes = "d4:info" + std::string(bad) + "12:piece layersdee";
        auto doc = be::views::parse_view(be::as_bytes(bytes));
        if (!BOOST_TEST(doc.has_value())) {
            return;
        }
        ec = webcpp::codecs::decode_into(be::format(), bytes, value).error();
        BOOST_TEST(ec);
        auto staged = saved;
        error_code projected;
        be::adapters::project(doc->root(), staged, projected);
        BOOST_TEST(projected == ec && staged == saved);
        BOOST_TEST(webcpp::codecs::decode_into(be::format(), wire, value));
        BOOST_TEST(value == saved);
        if (bad.contains("i256e")) {
            BOOST_TEST(ec == be::errc::integer_overflow);
        }
    }

    // Check the bytes on the wire independently of the map's own iteration order.
    auto& layers = value.layers;
    ec = webcpp::codecs::decode_into(be::format(), "d1:b0:1:a0:e", layers).error();
    BOOST_TEST(ec == be::errc::unordered_dictionary_keys);
    ec = webcpp::codecs::decode_into(be::format(), "d0:0:0:0:e", layers).error();
    BOOST_TEST(ec == be::errc::duplicate_dictionary_key);

    // Different wire keys can identify the same destination entry.
    std::map<std::string, int, model::by_length> out;
    constexpr auto collision = "d1:ai1e1:bi2ee"sv;
    ec = webcpp::codecs::decode_into(be::format(), collision, out).error();
    BOOST_TEST(ec == be::errc::sink_error);
    auto doc = be::views::parse_view(be::as_bytes(collision));
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    be::adapters::project(doc->root(), out, ec);
    BOOST_TEST(ec == be::errc::sink_error);
}

}  // namespace

int main() {
    round_trip(sample(), wire);
    round_trip(
        model::limits{
            .low = std::numeric_limits<std::int64_t>::min(),
            .high = std::numeric_limits<std::uint64_t>::max(),
        },
        "d0:i18446744073709551615e3:k\0\xff"
        "i-9223372036854775808ee"sv);
    // A nested list uses the same empty and binary record keys.
    round_trip(std::vector<std::vector<model::limits>>{{{.low = -5, .high = 9}}, {}},
               "lld0:i9e3:k\0\xff"
               "i-5eeelee"sv);
    round_trip(std::string("a\0b", 3), "3:a\0b"sv);
    round_trip(-42, "i-42e");
    using table = std::map<std::string, std::vector<int>, std::greater<>>;
    round_trip(table{{"a", {-1, 2}}, {"b", {}}}, "d1:ali-1ei2ee1:blee");
    using index = boost::container::flat_map<std::string, model::file>;
    round_trip(index{{"x", {.path = {"z"}, .size = 1}}}, "d1:xd6:lengthi1e4:pathl1:zeee");
    incremental();
    codec();
    errors();
    return boost::report_errors();
}
