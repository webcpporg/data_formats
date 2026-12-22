// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <array>
#include <boost/core/lightweight_test.hpp>
#include <cstdint>
#include <new>
#include <span>
#include <webcpp/data_formats/cbor/adapters/handler.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/cursor.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>
#include <webcpp/data_formats/cbor/view.hpp>
#include <webcpp/data_formats/cbor/views/index.hpp>
#include "allocation_support/hooks.hpp"

namespace {
namespace cbor = webcpp::data_formats::cbor;

void aligned_allocation_hooks_observe_and_release_memory() {
    // Scenario: aligned allocation instrumentation.
    // Given zero-sized and non-multiple requests with 64-byte alignment.
    // When allocate and release scalar and array storage through the replacements.
    // Then each allocation is counted once, aligned correctly and released safely.

    constexpr std::align_val_t alignment{64};
    for (auto const size : std::array<std::size_t, 2>{0, 65}) {
        const auto before = allocation_hooks::count();
        void* scalar = ::operator new(size, alignment);
        BOOST_TEST_EQ(allocation_hooks::count(), before + 1);
        BOOST_TEST_EQ(reinterpret_cast<std::uintptr_t>(scalar) % 64, 0U);
        ::operator delete(scalar, alignment);

        void* array = ::operator new[](size, alignment);
        BOOST_TEST_EQ(allocation_hooks::count(), before + 2);
        BOOST_TEST_EQ(reinterpret_cast<std::uintptr_t>(array) % 64, 0U);
        ::operator delete[](array, alignment);
    }
}

/** Exercises lazy descriptor copies and advancement inside the measured interval. */
bool check_lazy(cbor::bytes_view input) {
    bool okay = true;
    auto view = cbor::views::read(input);
    if (view) {
        auto array = view->root().as_array();
        okay = okay && array.has_value();
        if (array) {
            auto it = array->begin();
            auto const copy = it;
            okay = okay && (*it).has_value() && (*copy).has_value();
            ++it;
            okay = okay && it == array->end();
        }
    } else {
        okay = false;
    }
    return okay;
}

/** Repeats indexed iterator positions using only the caller's records. */
bool check_index(cbor::bytes_view indexed_input, std::span<cbor::views::index_record> records) {
    bool okay = true;
    auto indexed_document = cbor::views::read(indexed_input);
    if (indexed_document) {
        auto array = indexed_document->root().as_array();
        if (array) {
            cbor::views::index_workspace workspace(records);
            auto indexed = array->indexed(workspace);
            okay = okay && indexed.has_value();
            if (indexed) {
                auto const position = indexed->begin();
                for (unsigned repeat = 0; repeat < 10000; ++repeat) {
                    auto copy = position;
                    ++copy;
                    const auto number = (*copy).as_uint64();
                    okay = okay && number.has_value() && *number == 2;
                }
            }
        } else {
            okay = false;
        }
    } else {
        okay = false;
    }
    return okay;
}

// Full-capacity traversal, index operations, parser/encoder state and failures use no heap.
void bounded_core() {
    // Scenario: bounded core.
    // Given allocation counters, caller buffers and maximum-depth data.
    // When exercise core success, errors, formatting and indexed traversal.
    // Then none of these bounded core paths allocates.

    std::array<std::uint8_t, 65> input{};
    input.fill(0x81);
    input.back() = 0;
    std::array<std::uint8_t, 66> too_deep{};
    too_deep.fill(0x81);
    too_deep.back() = 0;
    std::array<std::uint8_t, 128> output{};
    std::array<char, 512> diagnostic_text{};
    const std::array<std::uint8_t, 4> malformed{0x81, 0x62, 0xc0, 0xae};
    const std::array<std::uint8_t, 3> indexed_input{0x82, 1, 2};
    std::array<cbor::views::index_record, 2> records{};
    const auto before = allocation_hooks::count();
    bool okay = cbor::views::validate(input).has_value();
    auto const deep = cbor::views::validate(too_deep);
    okay = okay && !deep;
    auto const invalid = cbor::views::validate(malformed);
    okay = okay && !invalid;
    if (!invalid) {
        auto const formatted = cbor::format_diagnostic(invalid.error(), diagnostic_text);
        okay = okay && formatted.has_value();
    }
    okay = check_lazy(input) && okay;
    cbor::bytes_cursor cursor(input);
    for (;;) {
        auto event = cursor.next();
        if (!event) {
            okay = false;
            break;
        }
        if (!*event) {
            break;
        }
    }
    auto parser = cbor::basic_parser(cbor::adapters::event_handler(
        [](cbor::event_view const&) -> cbor::result<cbor::event_action> {
            return cbor::event_action::proceed;
        }));
    for (auto byte : input) {
        auto const progress = parser.write_some({&byte, 1});
        okay = okay && progress.has_value();
    }
    okay = okay && parser.finish().has_value();
    cbor::bytes_encoder encoder{cbor::span_sink(output)};
    for (unsigned i = 0; i < 64; ++i) {
        okay = okay && encoder.begin_array(1).has_value();
    }
    okay = okay && encoder.unsigned_integer(0).has_value();
    for (unsigned i = 0; i < 64; ++i) {
        okay = okay && encoder.end_array().has_value();
    }
    okay = okay && encoder.finish().has_value();
    encoder.reset(cbor::span_sink(std::span(output).first(0)));
    okay = okay && !encoder.null() && !encoder.finish();
    okay = check_index(indexed_input, records) && okay;
    const auto after = allocation_hooks::count();
    BOOST_TEST(okay);
    BOOST_TEST_EQ(before, after);
}

}  // namespace

int main() {
    const auto before = allocation_hooks::count();
    void* check = ::operator new(8);
    BOOST_TEST_EQ(allocation_hooks::count(), before + 1);
    ::operator delete(check);
    aligned_allocation_hooks_observe_and_release_memory();
    bounded_core();
    return boost::report_errors();
}
