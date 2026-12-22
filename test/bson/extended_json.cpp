// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Extended JSON cases outside the pinned BSON corpus.

#include "build.hpp"

#include <webcpp/data_formats/bson/decimal128_text.hpp>
#include <webcpp/data_formats/bson/detail/extended_json_input.hpp>
#include <webcpp/data_formats/bson/extended_json.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/json/basic_parser_impl.hpp>
#include <boost/json/parse_options.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace {

namespace bson = webcpp::data_formats::bson;
using bson::errc;
using namespace webcpp::test;

void expect(std::string_view text, bytes const& expected) {
    bytes output;
    bson::append_sink<bytes> sink(output);
    bson::encoder out(sink);
    auto const r = bson::adapters::write(out, bson::extended_json{text});
    BOOST_TEST(r);
    BOOST_TEST(out.done());
    BOOST_TEST(output == expected);
}

std::size_t reject(std::string_view text, errc reason) {
    bytes output;
    bson::append_sink<bytes> sink(output);
    bson::encoder out(sink);
    auto const r = bson::adapters::write(out, bson::extended_json{text});
    BOOST_TEST(!r && r.error() == reason);
    BOOST_TEST(!out.done());
    auto const written = output.size();
    out.reset();
    output.clear();
    BOOST_TEST(bson::adapters::write(out, bson::extended_json{"{}"}));
    BOOST_TEST(output == doc({}));
    return written;
}

void reject_input(std::string_view text, errc reason) {
    BOOST_TEST_EQ(reject(text, reason), 0U);
}

void wrappers() {
    // Type wrapper rules apply to nested values only.
    expect(R"({"$oid":1,"x":{"$ref":2}})",
           doc({elem(0x10, "$oid", i32(1)), elem(0x03, "x", doc({elem(0x10, "$ref", i32(2))}))}));
    expect(R"({"x":{"$binary":{"subType":"A","base64":"AQ=="}}})",
           doc({elem(0x05, "x", binary(10, byte1(1)))}));
    expect(R"({"x":{"$date":"1970-01-01T01:00:00.1+01:00"}})", doc({elem(0x09, "x", le(100, 8))}));
    expect(R"({"x":{"$scope":{"a":1},"$code":"f"}})",
           doc({elem(0x0f, "x", code_with_scope("f", doc({elem(0x10, "a", i32(1))})))}));
    reject(R"({"x":{"$scope":{}}})", errc::invalid_extended_json);
    reject(R"({"x":{"$binary":{"subType":"000","base64":""}}})", errc::invalid_extended_json);
    reject(R"({"x":{"$binary":{"subType":"01","base64":"AB=="}}})", errc::invalid_extended_json);
    reject(R"({"x":{"$date":"2023-02-29T00:00:00Z"}})", errc::invalid_extended_json);
    reject(R"({"x":{"$date":"1970-01-01T00:00:00.0001Z"}})", errc::invalid_extended_json);
    reject(R"({"x":{"$timestamp":{"t":4294967296,"i":1}}})", errc::invalid_extended_json);
    reject(R"({"x":{"$numberInt":"2147483648"}})", errc::invalid_extended_json);
    reject(R"({"x":{"$numberLong":"9223372036854775808"}})", errc::invalid_extended_json);
    reject(R"({"x":{"$numberDouble":"1e9999"}})", errc::invalid_extended_json);
    reject(R"({"x":{"$numberDecimal":"1e-6177"}})", errc::invalid_decimal128_text);
}

void inputs() {
    reject_input("", errc::invalid_extended_json);
    reject_input("[]", errc::root_not_document);
    reject_input("{} {}", errc::invalid_extended_json);
    reject_input(R"({"a":1,})", errc::invalid_extended_json);
    reject_input(R"({"a":1,"\u0061":2})", errc::duplicate_key);
    reject_input(R"({"a":[{"x":1,"x":1}]})", errc::duplicate_key);
    reject_input(R"({"a":9223372036854775808})", errc::integer_overflow);
    reject_input(R"({"a":-9223372036854775809})", errc::integer_overflow);
    reject_input(R"({"a":11111111111111111111111111111111111111})", errc::integer_overflow);
    reject_input(R"({"a":1e9999})", errc::invalid_extended_json);
    reject_input("{\"a\":\"\xff\"}", errc::invalid_extended_json);
}

// A fragment can end anywhere in the significand or exponent. Check the
// actual callbacks, including a complete number followed by a second one.
void split_number(std::string_view text, errc expected) {
    namespace extjson = bson::adapters::detail::extjson;
    boost::json::parse_options options;
    options.numbers = boost::json::number_precision::precise;
    for (std::size_t split = 1; split < text.size(); ++split) {
        boost::json::basic_parser<extjson::input_handler> parser(options);
        boost::system::error_code ec;
        auto const prefix = text.substr(0, split);
        parser.write_some(true, prefix.data(), prefix.size(), ec);
        if (!ec) {
            auto const suffix = text.substr(split);
            parser.write_some(false, suffix.data(), suffix.size(), ec);
        }
        if (expected == errc::success) {
            BOOST_TEST(!ec && parser.done());
        } else {
            BOOST_TEST(ec == expected);
        }
    }
}

void doubles() {
    // A nonzero significand below half the least subnormal rounds to zero.
    reject_input(R"({"x":1e-9999})", errc::invalid_extended_json);
    reject_input(R"({"x":-1E-9999})", errc::invalid_extended_json);
    reject_input(R"({"a":1,"x":[0,-0.001e-500]})", errc::invalid_extended_json);
    reject_input(R"({"x":2.47e-324})", errc::invalid_extended_json);
    reject_input(R"({"x":0.)" + std::string(512, '0') + "1}", errc::invalid_extended_json);
    reject(R"({"x":{"$numberDouble":"1e-9999"}})", errc::invalid_extended_json);
    reject(R"({"x":{"$numberDouble":"-1e-9999"}})", errc::invalid_extended_json);

    // Exponent digits do not contribute to the significand.
    expect(R"({"x":2.48e-324,"y":-0e-9999,"z":0.0E123})",
           doc({
               elem(0x01, "x", le(1, 8)),
               elem(0x01, "y", le(0x8000000000000000ULL, 8)),
               elem(0x01, "z", le(0, 8)),
           }));
    expect(R"({"x":-5e-324})", doc({elem(0x01, "x", le(0x8000000000000001ULL, 8))}));
    expect(R"({"x":{"$numberDouble":"5e-324"}})", doc({elem(0x01, "x", le(1, 8))}));

    split_number(R"({"x":-0.0001E-9999})", errc::invalid_extended_json);
    split_number(R"({"x":0.0e23,"y":2.48e-324,"z":-0E-9999})", errc::success);
    split_number(R"({"x":1,"y":-0.0})", errc::success);
    split_number(R"({"x":-9223372036854775809})", errc::integer_overflow);
}

std::string nested(std::size_t depth) {
    return R"({"a":)" + std::string(depth - 1, '[') + "0" + std::string(depth - 1, ']') + "}";
}

void limits() {
    reject(nested(129), errc::depth_limit_exceeded);
    reject(nested(201), errc::depth_limit_exceeded);
    bson::encode_options opts;
    opts.limits.max_depth = 200;
    bson::count_sink count;
    bson::encoder deep(count, opts);
    BOOST_TEST(bson::adapters::write(deep, bson::extended_json{nested(200)}));
    BOOST_TEST(deep.done());

    std::array<std::byte, 4> buffer{};
    bson::span_sink sink(buffer);
    bson::encoder out(sink);
    auto const r = bson::adapters::write(out, bson::extended_json{"{}"});
    BOOST_TEST(!r && r.error() == webcpp::wire::errc::insufficient_buffer);
    auto const sticky = bson::adapters::write(out, bson::extended_json{"["});
    BOOST_TEST(!sticky && sticky.error() == webcpp::wire::errc::insufficient_buffer);
}

void decimals() {
    auto const zeros = std::string(2048, '0');
    auto const exact = bson::parse_decimal128("1" + zeros + "e-2048");
    BOOST_TEST(exact && bson::format_decimal128(*exact) == "1." + std::string(33, '0'));
    auto const huge = std::string(512, '9');
    auto const zero = bson::parse_decimal128("-0e-" + huge);
    BOOST_TEST(zero && bson::format_decimal128(*zero) == "-0E-6176");
    BOOST_TEST(!bson::parse_decimal128("1e-" + huge));
    BOOST_TEST(!bson::parse_decimal128("0e" + huge + "x"));
    BOOST_TEST(!bson::parse_decimal128("1." + zeros + "1"));
}

}  // namespace

int main() {
    wrappers();
    inputs();
    doubles();
    limits();
    decimals();
    return boost::report_errors();
}
