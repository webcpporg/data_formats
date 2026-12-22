// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Name precedence on every path: adapters::field_name wins over
// webcpp::wire::field_name, which wins over the described identifier.

#include "../support/result.hpp"

#include <webcpp/data_formats/bencode/adapters.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace be = webcpp::data_formats::bencode;
namespace wire = webcpp::wire;
namespace codecs = webcpp::codecs;
using code = boost::system::error_code;
using namespace std::string_view_literals;

namespace model {
namespace {
struct names {
    int both{};
    int shared{};
    int plain{};
    bool operator==(names const&) const = default;
};
BOOST_DESCRIBE_STRUCT(names, (), (both, shared, plain))

// A non-null empty override still wins over a shared name.
struct empty {
    int a{};
    int b{};
    bool operator==(empty const&) const = default;
};
BOOST_DESCRIBE_STRUCT(empty, (), (a, b))
}  // namespace
}  // namespace model

template <>
inline constexpr std::string_view be::adapters::field_name<&model::names::both> = "b-format"sv;
template <>
inline constexpr std::string_view wire::field_name<&model::names::both> = "b-shared"sv;
template <>
inline constexpr std::string_view wire::field_name<&model::names::shared> = "s-shared"sv;
template <>
inline constexpr std::string_view be::adapters::field_name<&model::empty::a> = ""sv;
template <>
inline constexpr std::string_view wire::field_name<&model::empty::a> = "x"sv;
template <>
inline constexpr std::string_view wire::field_name<&model::empty::b> = "y"sv;

namespace {
using layout = wire::record_schema<model::names, be::adapters::wire_binding>;
static_assert(layout::declared[0] == "b-format");
static_assert(layout::declared[1] == "s-shared");
static_assert(layout::declared[2] == "plain");
// Bencode order: b-format, plain, s-shared.
static_assert(layout::permutation(wire::key_order::bytewise)[1] == 2);
static_assert(wire::record_schema<model::empty, be::adapters::wire_binding>::declared[0].empty());

template <class T>
code read_cursor(T& out, std::string_view bytes) {
    code ec;
    be::cursor native(be::as_bytes(bytes));
    be::adapters::wire_cursor events(native, ec);
    if (ec) {
        return ec;
    }
    wire::typed_reader<T, be::adapters::wire_binding> reader(out);
    wire::drive(events, reader, ec);
    return ec;
}

template <class T>
void every_path(T const& value, std::string_view bytes) {
    code ec;
    BOOST_TEST(test_support::take(webcpp::codecs::encode(be::format(), value,
                                                         webcpp::codecs::tokens::return_string),
                                  ec) == bytes &&
               !ec);
    be::serializer one;
    one.reset(&value);
    std::string drained;
    std::array<char, 1> c{};
    while (!one.done()) {
        auto const part = one.read(c.data(), c.size(), ec);
        if (!BOOST_TEST(!ec)) {
            break;
        }
        drained.append(part);
    }
    BOOST_TEST(drained == bytes);
    T direct{};
    T projected{};
    T generic{};
    ec = webcpp::codecs::decode_into(be::format(), bytes, direct).error();
    BOOST_TEST(!ec && direct == value);
    auto doc = be::views::parse_view(be::as_bytes(bytes));
    if (BOOST_TEST(doc.has_value())) {
        be::adapters::project(doc->root(), projected, ec);
        BOOST_TEST(!ec && projected == value);
    }
    BOOST_TEST(!read_cursor(generic, bytes) && generic == value);
    auto encoded = codecs::encode(be::format(), value);
    BOOST_TEST(encoded && be::as_text(std::as_bytes(std::span(*encoded))) == bytes);
    auto decoded = codecs::decode<T>(be::format(), *encoded);
    BOOST_TEST(decoded && *decoded == value);
}

/** A losing name is an unknown key on every input path. */
template <class T>
void rejected(std::string_view bytes) {
    code ec;
    T direct{};
    T projected{};
    T generic{};
    ec = webcpp::codecs::decode_into(be::format(), bytes, direct).error();
    BOOST_TEST(ec == be::errc::conversion_failed);
    auto doc = be::views::parse_view(be::as_bytes(bytes));
    if (BOOST_TEST(doc.has_value())) {
        be::adapters::project(doc->root(), projected, ec);
        BOOST_TEST(ec == be::errc::conversion_failed);
    }
    BOOST_TEST(read_cursor(generic, bytes) == be::errc::conversion_failed);
}
}  // namespace

int main() {
    every_path(model::names{.both = 1, .shared = 2, .plain = 3},
               "d8:b-formati1e5:plaini3e8:s-sharedi2ee"sv);
    every_path(model::empty{.a = 1, .b = 2}, "d0:i1e1:yi2ee"sv);
    // The shared name and the identifier of an overridden member lose.
    rejected<model::names>("d8:b-sharedi1e5:plaini3e8:s-sharedi2ee"sv);
    rejected<model::names>("d4:bothi1e5:plaini3e8:s-sharedi2ee"sv);
    rejected<model::names>("d8:b-formati1e5:plaini3e6:sharedi2ee"sv);
    rejected<model::empty>("d1:xi1e1:yi2ee"sv);
    return boost::report_errors();
}
