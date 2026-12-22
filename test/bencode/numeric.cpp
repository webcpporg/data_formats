// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <boost/core/lightweight_test.hpp>
#include <concepts>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <webcpp/data_formats/bencode/views.hpp>

namespace be = webcpp::data_formats::bencode;
using node = be::views::value_view;

template <class T>
concept convertible = requires(node const& n) {
    { n.try_to_number<T>() } noexcept -> std::same_as<boost::system::result<T>>;
};
template <class T>
concept has_throwing_conversion = requires(T const& n) { n.template to_number<int>(); };

static_assert(convertible<std::uint8_t> && convertible<std::int64_t>);
static_assert(!convertible<bool> && !convertible<char> && !convertible<char16_t>);
static_assert(!convertible<double> && !convertible<int const>);
static_assert(std::same_as<decltype(std::declval<node>().kind()), be::kind>);
static_assert(std::same_as<decltype(std::declval<node>().get_integer()), std::string_view>);
static_assert(noexcept(std::declval<node>().get_integer()));
static_assert(sizeof(node) == sizeof(be::views::detail::position));
#ifdef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
static_assert(!has_throwing_conversion<node>);
#else
static_assert(has_throwing_conversion<node>);
#endif

namespace {

template <class T>
void reject(node v, be::errc expected) {
    auto const result = v.try_to_number<T>();
    if (!BOOST_TEST(!result)) {
        return;
    }
    BOOST_TEST(result.error() == expected);
    auto const error = result.error();
    BOOST_TEST(std::string_view(error.category().name()) == "webcpp.bencode");
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    bool threw = false;
    try {
        (void)v.to_number<T>();
    } catch (boost::system::system_error const& e) {
        threw = e.code() == expected;
    }
    BOOST_TEST(threw);
#endif
}

template <class T>
void accept(std::string_view wire, T expected) {
    auto doc = be::views::parse_view(be::as_bytes(wire));
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    auto const v = doc->root();
    if (!BOOST_TEST(v.kind() == be::kind::integer && v.is_integer())) {
        return;
    }
    auto const digits = v.get_integer();
    BOOST_TEST(digits.data() == wire.data() + 1 && digits == wire.substr(1, wire.size() - 2));
    auto result = v.try_to_number<T>();
    BOOST_TEST(result && *result == expected);
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    BOOST_TEST(v.to_number<T>() == expected);
#endif
}

void check_kinds() {
    std::string input = "li-42e3:-42i18446744073709551616ei0eledee";
    std::string_view detached;
    {
        auto doc = be::views::parse_view(be::as_bytes(input));
        if (!BOOST_TEST(doc.has_value())) {
            return;
        }
        auto const root = doc->root();
        auto sig = root.at(std::size_t{0});
        auto text = root.at(1);
        auto huge = root.at(2);
        auto zero = root.at(3);
        auto array = root.at(4);
        auto object = root.at(5);
        if (!BOOST_TEST(sig && text && huge && zero && array && object)) {
            return;
        }
        BOOST_TEST(sig->kind() == be::kind::integer && sig->is_integer());
        BOOST_TEST(sig->get_integer() == "-42" && sig->get_integer().data() == input.data() + 2);
        BOOST_TEST(text->kind() == be::kind::byte_string && !text->is_integer());
        BOOST_TEST(be::as_text(text->payload_bytes()) == sig->get_integer());
        BOOST_TEST(array->kind() == be::kind::array && !array->is_integer());
        BOOST_TEST(object->kind() == be::kind::object && !object->is_integer());
        for (auto const v : {*text, *array, *object, root}) {
            reject<std::int16_t>(v, be::errc::type_mismatch);
        }
        reject<std::uint64_t>(*sig, be::errc::integer_overflow);
        auto number = sig->try_to_number<std::int16_t>();
        BOOST_TEST(number && *number == -42);
        auto z = zero->try_to_number<std::uint8_t>();
        BOOST_TEST(z && *z == 0 && zero->get_integer() == "0");
        reject<std::uint64_t>(*huge, be::errc::integer_overflow);
        detached = huge->get_integer();
        BOOST_TEST(detached.data() == input.data() + 12);
    }
    // The borrowed text no longer needs an index. Its input is still alive.
    BOOST_TEST(detached == "18446744073709551616" && detached.data() == input.data() + 12);
}

}  // namespace

int main() {
    check_kinds();
    accept<std::int8_t>("i-128e", -128);
    accept<std::int8_t>("i127e", 127);
    accept<std::uint8_t>("i255e", 255);
    accept<std::int16_t>("i-32768e", -32768);
    accept<std::uint32_t>("i4294967295e", UINT32_MAX);
    accept<std::int64_t>("i-9223372036854775808e", INT64_MIN);
    accept<std::int64_t>("i9223372036854775807e", INT64_MAX);
    accept<std::uint64_t>("i18446744073709551615e", UINT64_MAX);
    for (std::string_view const invalid : {"i-0e", "i+1e", "i00e", "ie", "i-e", "i1.0e", "i1eX"}) {
        BOOST_TEST(!be::views::parse_view(be::as_bytes(invalid)));
    }
    auto wide = be::views::parse_view(be::as_bytes("i256e"));
    if (BOOST_TEST(wide.has_value())) {
        auto const v = wide->root();
        reject<std::uint8_t>(v, be::errc::integer_overflow);
        auto n = v.try_to_number<std::uint16_t>();
        BOOST_TEST(n && *n == 256 && v.get_integer() == "256");
    }
    return boost::report_errors();
}
