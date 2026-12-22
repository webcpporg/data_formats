// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// char has no CBOR mapping: it is neither text nor an integer, so a record
// holding one is refused at compile time instead of being guessed.

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>

#include <boost/describe.hpp>

#include <array>
#include <cstdint>

struct letter {
    char value{};
};
BOOST_DESCRIBE_STRUCT(letter, (), (value))

int main() {
    std::array<std::uint8_t, 16> out{};
    webcpp::data_formats::cbor::bytes_encoder encoder{
        webcpp::data_formats::cbor::span_sink(webcpp::data_formats::cbor::writable_bytes(out))};
    return webcpp::data_formats::cbor::adapters::write(encoder, letter{'a'}).has_value() ? 0 : 1;
}
