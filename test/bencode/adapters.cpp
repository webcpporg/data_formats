// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include "../support/result.hpp"

#include <webcpp/data_formats/bencode/adapters.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <boost/circular_buffer.hpp>
#include <boost/container/vector.hpp>
#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace be = webcpp::data_formats::bencode;
namespace codecs = webcpp::codecs;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {

namespace model {
struct item {
    std::string b;
    std::int16_t a{};
    bool operator==(item const&) const = default;
};
BOOST_DESCRIBE_STRUCT(item, (), (b, a))

// Described fields must not be silently omitted or treated as a range.
struct derived : item {
    int c;
};
BOOST_DESCRIBE_STRUCT(derived, (item), (c))

struct ambiguous : std::vector<item> {
    bool ignored;
};
BOOST_DESCRIBE_STRUCT(ambiguous, (), (ignored))

struct hidden {
    int a;

private:
    int b_;
    BOOST_DESCRIBE_CLASS(hidden, (), (a), (), (b_))
};

struct odd_response : std::vector<item> {
    static int push_back(item&& /*unused*/) { return 1; }
};

struct loses_rows : std::vector<item> {
    void push_back(item&& /*unused*/) {}
};

struct refusal : std::vector<item> {
    static bool push_back(item&& /*unused*/) { return false; }
};

struct encoded {
    unsigned x{};
};
BOOST_DESCRIBE_STRUCT(encoded, (), (x))

// ADL overrides the longer default object in both sizing and writing.
auto bencode_cursor(encoded const& v) {
    return [n = v.x](auto& writer) { return writer.integer(n); };
}

struct stuck {};

auto bencode_cursor(stuck const& /*unused*/) {
    return [](auto&) -> be::result<void> { return {}; };
}

struct invalid {};

// Only the concept checks name it.
[[maybe_unused]] auto bencode_cursor(invalid const& /*unused*/) {
    return 0;
}
}  // namespace model

template <class T>
concept readable = requires(T& dest, be::views::value_view v, error_code& ec) {
    webcpp::codecs::decode_into(be::format(), ""sv, dest);
    be::adapters::project(v, dest, ec);
};
static_assert(!readable<model::derived> && !be::serializable<model::derived>);
static_assert(!readable<model::ambiguous> && !be::serializable<model::ambiguous>);
static_assert(!readable<model::hidden> && !be::serializable<model::hidden>);
static_assert(!readable<model::odd_response>);
static_assert(!be::serializable<model::invalid>);
static_assert(!codecs::encodable<model::invalid, be::format>);
static_assert(codecs::encodable<model::stuck, be::format>);
using batch = std::vector<model::item>;

void projection() {
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload that keeps the array's length
    constexpr char input[] = "d1:ai-1e1:b3:a\0be";
    error_code ec;
    model::item item;
    ec = webcpp::codecs::decode_into(be::format(), be::as_bytes(input), item).error();
    BOOST_TEST(!ec && item.b == "a\0b"sv && item.a == -1);
    auto doc = be::views::parse_view(be::as_bytes(input));
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    std::error_code standard;
    model::item copy;
    be::adapters::project(doc->root(), copy, standard);
    BOOST_TEST(!standard && copy == item);
    standard = webcpp::codecs::decode_into(be::format(), be::as_bytes(input), copy).error();
    BOOST_TEST(!standard && copy == item);
    BOOST_TEST(test_support::take(webcpp::codecs::encode(be::format(), copy,
                                                         webcpp::codecs::tokens::return_string),
                                  standard) == be::as_text(be::as_bytes(input)) &&
               !standard);
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    webcpp::codecs::decode_into(be::format(), be::as_bytes(input), copy).value();
    be::adapters::project(doc->root(), copy);
    BOOST_TEST(copy == item);
    auto wrong = be::views::parse_view(be::as_bytes("de"));
    if (!BOOST_TEST(wrong.has_value())) {
        return;
    }
    bool threw = false;
    try {
        be::adapters::project(wrong->root(), copy);
    } catch (boost::system::system_error const& e) {
        threw = e.code() == be::errc::conversion_failed;
    }
    BOOST_TEST(threw);
#endif
    for (auto const wire : {
             "d1:ai32768e1:b0:e"sv,
             "d1:ai0e1:blee"sv,
             "d1:a0:1:b0:e"sv,
             "d1:ai1ee"sv,
             "d1:ai2e1:c0:e"sv,
         }) {
        auto invalid = be::views::parse_view(be::as_bytes(wire));
        if (!BOOST_TEST(invalid.has_value())) {
            continue;
        }
        error_code projected;
        ec = webcpp::codecs::decode_into(be::format(), wire, copy).error();
        auto staged = item;
        be::adapters::project(invalid->root(), staged, projected);
        BOOST_TEST(ec && ec == projected && staged == item);
        BOOST_TEST(webcpp::codecs::decode_into(be::format(), be::as_bytes(input), copy));
        BOOST_TEST(copy == item);
    }
}

void restart() {
    batch rows;
    be::parse_options opts;
    opts.policy = be::parsing_mode::inspect;
    be::parser_for<batch> parser(opts, &rows);
    error_code ec;
    for (auto const wire :
         {"ld01:ai1e1:b0:ee"sv, "ld1:ai1e1:b00:ee"sv, "ld1:b0:1:ai1eee"sv, "ld1:ai1e1:ai2eee"sv}) {
        parser.write_some(false, wire.data(), wire.size(), ec);
        BOOST_TEST(ec && rows.empty() && !parser.done());
        parser.reset();
    }
    constexpr auto truncated = "ld1:ai1e1:b8:abc"sv;
    parser.write_some(true, truncated.data(), truncated.size(), ec);
    BOOST_TEST(!ec && !parser.done());
    parser.reset();
    constexpr auto clean = "ld1:ai7e1:b0:ee"sv;
    parser.write_some(false, clean.data(), clean.size(), ec);
    BOOST_TEST(!ec && parser.done() && rows.size() == 1 && rows[0].a == 7 && rows[0].b.empty());
}

void row_errors() {
    batch rows;
    be::parser_for<batch> parser(be::parse_options(), &rows);
    auto const check = [&](std::string_view wire, std::size_t used, be::errc reason) {
        for (std::size_t cut = 0; cut <= wire.size(); ++cut) {
            parser.reset();
            error_code ec;
            auto const first = wire.substr(0, cut);
            auto n = parser.write_some(true, first.data(), first.size(), ec);
            if (!ec) {
                auto const rest = wire.substr(cut);
                n += parser.write_some(false, rest.data(), rest.size(), ec);
            }
            BOOST_TEST(n == used && ec == reason && !parser.done() && rows.empty());
        }
    };
    // Reject a wrong length at the colon and a wrong name at the first differing fragment.
    check("ld2:aaa"sv, 4, be::errc::conversion_failed);
    check("ld1:xi1eee"sv, 5, be::errc::conversion_failed);
    check("ld1:ai1eee"sv, 9, be::errc::conversion_failed);
    check("ld1:ai1e1:b0:1:ci3eee"sv, 15, be::errc::conversion_failed);
    check("ld1:alee"sv, 6, be::errc::type_mismatch);
    check("ld1:adeee"sv, 6, be::errc::type_mismatch);
    check("llee"sv, 2, be::errc::type_mismatch);
    check("li1ee"sv, 4, be::errc::type_mismatch);

    constexpr auto two = "ld1:ai1e1:b0:ed1:ai2e1:b0:ee"sv;
    be::format fmt;
    fmt.limits.max_array_elements = 1;
    auto const partial = codecs::decode_into(fmt, two, rows);
    BOOST_TEST(!partial && partial.error() == be::errc::element_limit_exceeded);
    BOOST_TEST(rows.size() == 1 && rows.front().a == 1);
}

void reuse_records() {
    constexpr auto broken = "ld1:ai1e1:b3:abced1:ai32768e1:b0:ee"sv;
    constexpr auto smaller = "ld1:ai7e1:b3:a\0bee"sv;
    batch rows(2);
    rows.reserve(8);
    rows.front().b.reserve(4096);
    auto const capacity = rows.capacity();

    auto const failed = codecs::decode_into(be::format(), broken, rows);
    BOOST_TEST(!failed && failed.error() == be::errc::integer_overflow);
    if (!BOOST_TEST(codecs::decode_into(be::format(), smaller, rows)) ||
        !BOOST_TEST(rows.size() == 1)) {
        return;
    }
    BOOST_TEST(rows.front().a == 7 && rows.front().b == "a\0b"sv);
    BOOST_TEST(rows.front().b.capacity() >= 4096);
    BOOST_TEST_EQ(rows.capacity(), capacity);

    // A checked sequence reuses its storage while staging each new element.
    boost::container::vector<model::item> checked;
    checked.reserve(8);
    auto const reserved = checked.capacity();
    auto const partial = codecs::decode_into(be::format(), broken, checked);
    BOOST_TEST(!partial && partial.error() == be::errc::integer_overflow);
    BOOST_TEST(checked.size() == 1 && checked.front().a == 1 && checked.front().b == "abc");
    BOOST_TEST(codecs::decode_into(be::format(), smaller, checked));
    BOOST_TEST(checked.size() == 1 && checked.front() == rows.front());
    BOOST_TEST_EQ(checked.capacity(), reserved);
}

template <class T>
void refuses(T& rows) {
    constexpr auto wire = "ld1:ai1e1:b0:ed1:ai2e1:b0:ee"sv;
    error_code ec;
    ec = webcpp::codecs::decode_into(be::format(), wire, rows).error();
    BOOST_TEST(ec == be::errc::sink_error);
    auto doc = be::views::parse_view(be::as_bytes(wire));
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    be::adapters::project(doc->root(), rows, ec);
    BOOST_TEST(ec == be::errc::sink_error);
}

void cursors() {
    error_code ec;
    model::encoded const x{12};
    BOOST_TEST(test_support::take(
                   webcpp::codecs::encode(be::format(), x, webcpp::codecs::tokens::return_string),
                   ec) == "i12e" &&
               !ec);
    BOOST_TEST_EQ(codecs::encoded_size(be::format(), x), 4u);
    auto bytes = codecs::encode(be::format(), x);
    BOOST_TEST(bytes && be::as_text(std::as_bytes(std::span(*bytes))) == "i12e");
    auto const failure = codecs::encode(be::format(), model::stuck{});
    BOOST_TEST(!failure && failure.error() == be::errc::invalid_state);
    auto const string_failure =
        webcpp::codecs::encode(be::format(), model::stuck{}, webcpp::codecs::tokens::return_string);
    BOOST_TEST(!string_failure && string_failure.error() == be::errc::invalid_state);
}

}  // namespace

int main() {
    projection();
    restart();
    row_errors();
    reuse_records();
    boost::circular_buffer<model::item> bounded(1);
    refuses(bounded);
    BOOST_TEST(bounded.size() == 1 && bounded.front().a == 1);
    model::loses_rows lost;
    refuses(lost);
    model::refusal rejected;
    refuses(rejected);
    cursors();
    return boost::report_errors();
}
