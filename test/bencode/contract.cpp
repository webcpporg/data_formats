// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <string>
#include <string_view>
#include <webcpp/data_formats/bencode.hpp>

namespace bc = webcpp::data_formats::bencode;
using namespace std::literals;

namespace {
struct sample {
    std::string_view wire;
    bool valid;
};

constexpr auto vectors = std::to_array<sample>({
    {.wire = "i0e", .valid = true},
    {.wire = "i42e", .valid = true},
    {.wire = "i-42e", .valid = true},
    {.wire = "0:", .valid = true},
    {.wire = "5:hello", .valid = true},
    {.wire = "le", .valid = true},
    {.wire = "de", .valid = true},
    {.wire = "li1ei2ei3ee", .valid = true},
    {.wire = "d1:ai1e1:bi2ee", .valid = true},
    {.wire = "i18446744073709551616e", .valid = true},
    {.wire = "i-9223372036854775809e", .valid = true},
    {.wire = "d4:infod4:name1:xee", .valid = true},
    {.wire = "lll0:eee", .valid = true},
    {.wire = "d0:de1:xlee", .valid = true},
    {.wire = "3:a\0b"sv, .valid = true},
    {.wire = "10:0123456789", .valid = true},
    {
        .wire = "d1:\x80"
                "i0e1:\xff"
                "0:e",
        .valid = true,
    },
    {.wire = "", .valid = false},
    {.wire = "d", .valid = false},
    {.wire = "l", .valid = false},
    {.wire = "di1ei0ee", .valid = false},
    {.wire = "d1:ae", .valid = false},
    {.wire = "d1:ai1e1:ai2ee", .valid = false},
    {.wire = "d1:bi1e1:ai2ee", .valid = false},
    {.wire = "03:abc", .valid = false},
    {.wire = "i-0e", .valid = false},
    {.wire = "ie", .valid = false},
    {.wire = "i03e", .valid = false},
    {.wire = "i+42e", .valid = false},
    {.wire = "i42", .valid = false},
    {.wire = "i1ei2e", .valid = false},
    {.wire = "1a", .valid = false},
    {.wire = "4:abc", .valid = false},
    {.wire = "18446744073709551616:", .valid = false},
    {.wire = "-1:x", .valid = false},
    {.wire = "i0eX", .valid = false},
});

// Reproduce the bytes using only checked operations on borrowed nodes. Recurses once per
// nesting level of a vector, a few levels at most.
template <class Writer>
// NOLINTNEXTLINE(misc-no-recursion)
bool replay(bc::views::value_view v, Writer& out) {
    if (v.is_integer()) {
        return out.integer(v.get_integer()).has_value();
    }
    if (v.is_byte_string()) {
        return out.bytes(v.payload_bytes()).has_value();
    }
    if (v.is_array()) {
        if (!out.begin_array()) {
            return false;
        }
        auto array = v.try_as_array();
        if (!array) {
            return false;
        }
        for (auto const child : *array) {
            if (!replay(child, out)) {
                return false;
            }
        }
        return out.end_array().has_value();
    }
    if (!out.begin_object()) {
        return false;
    }
    auto object = v.try_as_object();
    if (!object) {
        return false;
    }
    for (auto [key, child] : *object) {
        if (!out.key(key) || !replay(child, out)) {
            return false;
        }
    }
    return out.end_object().has_value();
}
}  // namespace

int main() {
    for (auto const& [wire, valid] : vectors) {
        auto const input = bc::as_bytes(wire);
        auto doc = bc::views::parse_view(input);
        BOOST_TEST(doc.has_value() == valid);
        BOOST_TEST(bc::validate_canonical(input).has_value() == valid);
        if (!valid || !doc) {
            continue;
        }
        for (std::size_t i = 0; i < input.size(); ++i) {
            BOOST_TEST(!bc::validate_canonical(input.first(i)));
            BOOST_TEST(!bc::views::parse_view(input.first(i)));
        }
        std::array<std::byte, 128> storage{};
        bc::span_sink sink(storage);
        bc::encoder out(sink);
        BOOST_TEST(replay(doc->root(), out));
        BOOST_TEST(out.finish().has_value());
        BOOST_TEST(bc::as_text(bc::byte_view(storage).first(sink.bytes_written())) == wire);
    }
    return boost::report_errors();
}
