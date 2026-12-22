// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#ifndef WEBCPP_DATA_FORMATS_CBOR_TEST_FUZZ_SUPPORT_HPP
#define WEBCPP_DATA_FORMATS_CBOR_TEST_FUZZ_SUPPORT_HPP
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <webcpp/data_formats/cbor/adapters/handler.hpp>
#include <webcpp/data_formats/cbor/cursor.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>
#include <webcpp/data_formats/cbor/view.hpp>

namespace corpus {
/** Reports an acceptance mismatch before terminating the fuzz execution. */
inline void report_disagreement(webcpp::data_formats::cbor::bytes_view input, bool valid,
                                bool cursor_valid, bool parser_valid) {
    if (std::fprintf(stderr, "Surface disagreement (%d %d %d): ", static_cast<int>(valid),
                     static_cast<int>(cursor_valid), static_cast<int>(parser_valid)) < 0) {
        std::abort();
    }
    for (auto const byte : input) {
        if (std::fprintf(stderr, "%02x", static_cast<unsigned>(byte)) < 0) {
            std::abort();
        }
    }
    if (std::fprintf(stderr, "\n") < 0) {
        std::abort();
    }
    std::abort();
}

/** Checks complete-root acceptance across public read surfaces with bounded
 * work. */
inline void check_input(webcpp::data_formats::cbor::bytes_view input) {
    namespace cbor = webcpp::data_formats::cbor;
    if (input.size() > 4096) {
        return;
    }
    cbor::read_options options;
    options.max_input_bytes = 4096;
    options.max_string_bytes = 4096;
    options.max_items = 4096;
    const bool valid = cbor::views::validate(input, options).has_value();
    cbor::bytes_cursor cursor(input, options);
    bool cursor_valid = true;
    std::size_t events = 0;
    for (;;) {
        auto event = cursor.next();
        if (!event) {
            cursor_valid = false;
            break;
        }
        if (!*event) {
            break;
        }
        if (++events > (input.size() * 8) + 16) {
            std::abort();
        }
    }
    auto parser =
        cbor::basic_parser(cbor::adapters::event_handler(
                               [](cbor::event_view const&) -> cbor::result<cbor::event_action> {
                                   return cbor::event_action::proceed;
                               }),
                           options);
    bool parser_valid = true;
    std::size_t at = 0;
    while (at < input.size()) {
        const auto length = (std::min)(input.size() - at, 1 + (at % 7));
        auto progress = parser.write_some(input.subspan(at, length));
        if (!progress) {
            parser_valid = false;
            break;
        }
        at += progress->consumed;
        if (progress->status == cbor::parse_status::item_complete) {
            break;
        }
        if (progress->consumed == 0) {
            std::abort();
        }
    }
    parser_valid = parser_valid && parser.finish().has_value() && at == input.size();
    if (valid != cursor_valid || valid != parser_valid) {
        report_disagreement(input, valid, cursor_valid, parser_valid);
    }
    auto lazy = cbor::views::read(input, options);
    if (valid && (!lazy || !lazy->validate())) {
        std::abort();
    }
}
}  // namespace corpus
#endif  // WEBCPP_DATA_FORMATS_CBOR_TEST_FUZZ_SUPPORT_HPP
