// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <array>
#include <cstdint>
#include <iostream>
#include <webcpp/data_formats/cbor/adapters/handler.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>

// tag::program[]
int main() {
    namespace cbor = webcpp::data_formats::cbor;
    std::uint64_t sum = 0;
    auto parser = cbor::basic_parser(cbor::adapters::event_handler(
        [&sum](cbor::event_view const& event) -> cbor::result<cbor::event_action> {
            if (event.type() == cbor::event_kind::unsigned_integer) {
                auto number = event.as_uint64();
                if (!number) {
                    return number.error();
                }
                sum += *number;
            }
            return cbor::event_action::proceed;
        }));
    const std::array<std::uint8_t, 2> first{0x82, 0x01};
    const std::array<std::uint8_t, 1> second{0x02};
    auto progress = parser.write_some(first);
    if (!progress || progress->status != cbor::parse_status::need_input) {
        return 1;
    }
    progress = parser.write_some(second);
    if (!progress || progress->status != cbor::parse_status::item_complete) {
        return 1;
    }
    if (!parser.finish()) {
        return 1;
    }
    std::cout << "sum: " << sum << '\n';
    return 0;
}

// end::program[]
