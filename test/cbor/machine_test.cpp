// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/detail/machine.hpp>
#include <webcpp/data_formats/cbor/detail/utf8.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace cbor = webcpp::data_formats::cbor;

namespace {

struct shallow : cbor::default_traits {
    static constexpr std::size_t max_depth = 2;
};

using engine = cbor::detail::machine<shallow>;
using kind = cbor::event_kind;
using cbor::detail::utf8_state;

bool step(engine& state, cbor::bytes_view input, std::size_t& consumed, kind expected,
          std::size_t advance) {
    const auto before = state.offset();
    const auto position = consumed;
    const auto event = state.next_event(input, consumed);
    return BOOST_TEST(event && *event && (**event).type() == expected) &&
           BOOST_TEST_EQ(consumed, position + advance) &&
           BOOST_TEST_EQ(state.offset(), before + advance);
}

void preparation_and_reset() {
    // The first failed preparation survives new input and subsequent diagnostics.
    engine state({.max_input_bytes = 1});
    const auto too_large = state.prepare(2);
    BOOST_TEST(!too_large && too_large.error().code == cbor::errc::size_limit);
    BOOST_TEST(state.invalid_state(false).code == cbor::errc::size_limit);
    const auto repeated = state.prepare(0);
    BOOST_TEST(!repeated && repeated.error().code == cbor::errc::size_limit);
    state.reset();
    BOOST_TEST(state.prepare(1).has_value());
    state.reset();
    BOOST_TEST(state.prepare(2).has_error());
    state.reset({.max_depth = shallow::max_depth + 1});
    const auto invalid = state.prepare(0);
    BOOST_TEST(!invalid && invalid.error().code == cbor::errc::invalid_options);

    // Discard a partial head inside an array, including both work charges.
    state.reset({.max_items = 2});
    constexpr auto prefix = std::to_array<std::uint8_t>({0x81, 0x1b, 0x01});
    std::size_t consumed = 0;
    if (!BOOST_TEST(state.prepare(0).has_value()) ||
        !step(state, prefix, consumed, kind::document_begin, 0) ||
        !step(state, prefix, consumed, kind::begin_array, 1)) {
        return;
    }
    const auto pending = state.next_event(prefix, consumed);
    BOOST_TEST(pending && !*pending);
    BOOST_TEST_EQ(consumed, prefix.size());
    state.reset();
    BOOST_TEST_EQ(state.offset(), 0U);
    constexpr auto replacement = std::to_array<std::uint8_t>({0x81, 0x00});
    consumed = 0;
    if (BOOST_TEST(state.prepare(replacement.size()).has_value()) &&
        step(state, replacement, consumed, kind::document_begin, 0) &&
        step(state, replacement, consumed, kind::begin_array, 1) &&
        step(state, replacement, consumed, kind::unsigned_integer, 1) &&
        step(state, replacement, consumed, kind::end_array, 0) &&
        step(state, replacement, consumed, kind::document_end, 0)) {
        BOOST_TEST(state.complete());
    }
}

void one_charge_for_a_fragmented_head() {
    // Reuse the same transport byte. A partial head cannot borrow the old span.
    constexpr auto head = std::to_array<std::uint8_t>({0x1b, 1, 2, 3, 4, 5, 6, 7, 8});
    engine state({.max_items = 1});
    std::size_t consumed = 0;
    if (!BOOST_TEST(state.prepare(0).has_value()) ||
        !step(state, {}, consumed, kind::document_begin, 0)) {
        return;
    }
    std::array<std::uint8_t, 1> slot{};
    for (std::size_t index = 0; index + 1 < head.size(); ++index) {
        slot.front() = head[index];
        consumed = 0;
        const auto pending = state.next_event(slot, consumed);
        BOOST_TEST_EQ(consumed, 1U);
        BOOST_TEST_EQ(state.offset(), index + 1);
        if (!BOOST_TEST(pending && !*pending)) {
            return;
        }
    }
    slot.front() = head.back();
    consumed = 0;
    const auto result = state.next_event(slot, consumed);
    if (!BOOST_TEST(result.has_value())) {
        return;
    }
    auto const& event = *result;
    if (!event.has_value()) {
        BOOST_ERROR("The ninth byte must complete the unsigned integer");
        return;
    }
    const auto value = event->as_uint64();
    BOOST_TEST(value && *value == 0x0102030405060708ULL);
    BOOST_TEST_EQ(event->location().offset, 0U);
    BOOST_TEST_EQ(consumed, 1U);
    BOOST_TEST_EQ(state.offset(), head.size());
    consumed = 0;
    if (!step(state, {}, consumed, kind::document_end, 0)) {
        return;
    }
    state.next_root();
    BOOST_TEST(!state.complete());
    if (step(state, slot, consumed, kind::document_begin, 0)) {
        const auto exhausted = state.next_event(slot, consumed);
        BOOST_TEST(!exhausted && exhausted.error().code == cbor::errc::size_limit);
        BOOST_TEST_EQ(consumed, 0U);
        BOOST_TEST_EQ(state.offset(), head.size());
    }
}

void terminal_string_at_maximum_depth() {
    // Two container frames leave one string slot. Fork halfway through a scalar.
    constexpr auto prefix = std::to_array<std::uint8_t>({0xa1, 0, 0x81, 0x69, 0xc2});
    engine state(cbor::read_options{});
    std::size_t consumed = 0;
    if (!BOOST_TEST(state.prepare(0).has_value()) ||
        !step(state, prefix, consumed, kind::document_begin, 0) ||
        !step(state, prefix, consumed, kind::begin_map, 1) ||
        !step(state, prefix, consumed, kind::unsigned_integer, 1) ||
        !step(state, prefix, consumed, kind::begin_array, 1) ||
        !step(state, prefix, consumed, kind::begin_text, 1) ||
        !step(state, prefix, consumed, kind::begin_text_chunk, 0) ||
        !step(state, prefix, consumed, kind::text_part, 1)) {
        return;
    }
    auto copy = state;
    constexpr auto ascii = std::to_array<std::uint8_t>({'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'});
    consumed = 0;
    const auto bad = state.next_event(ascii, consumed);
    BOOST_TEST_EQ(consumed, 1U);
    BOOST_TEST_EQ(state.offset(), prefix.size() + 1);
    if (BOOST_TEST(bad.has_error())) {
        const auto& error = bad.error();
        BOOST_TEST(error.code == cbor::errc::invalid_utf8);
        BOOST_TEST(error.offset == prefix.size());
        BOOST_TEST(error.item_offset == 3U);
        BOOST_TEST_EQ(error.path_size, 2U);
        BOOST_TEST(error.path[0].kind == cbor::path_kind::map_value);
        BOOST_TEST(error.path[1].kind == cbor::path_kind::array_element);
    }
    auto valid = ascii;
    valid.front() = 0xa2;
    consumed = 0;
    if (!step(copy, valid, consumed, kind::text_part, valid.size())) {
        return;
    }
    consumed = 0;
    for (const auto type : {
             kind::end_text_chunk,
             kind::end_text,
             kind::end_array,
             kind::end_map,
             kind::document_end,
         }) {
        if (!step(copy, {}, consumed, type, 0)) {
            return;
        }
    }
    BOOST_TEST(copy.complete());
}

constexpr auto word = sizeof(std::uint64_t);

void ascii_words_and_tails() {
    // Test every address residue, whole words, and tails with the first fault in each lane.
    alignas(std::uint64_t) std::array<std::uint8_t, 4 * word> storage{};
    storage.fill('x');
    for (std::size_t start = 0; start < word; ++start) {
        for (std::size_t length = 0; length <= 3 * word; ++length) {
            const auto bytes = std::span(storage).subspan(start, length);
            utf8_state valid;
            BOOST_TEST_EQ(valid.push_span(bytes), length);
            BOOST_TEST(valid.complete());
            for (std::size_t fault = 0; fault < length; ++fault) {
                bytes[fault] = 0x80;
                utf8_state malformed;
                BOOST_TEST_EQ(malformed.push_span(bytes), fault);
                bytes[fault] = 'x';
                BOOST_TEST(!malformed.complete());
                BOOST_TEST_EQ(malformed.push_span(bytes), 0U);
            }
        }
    }
}

void scalar_boundaries() {
    // U+10FFFF straddles two words. Every transport split must preserve its bounds.
    std::array<std::uint8_t, 3 * word> bytes{};
    bytes.fill('x');
    bytes[word - 1] = 0xf4;
    bytes[word] = 0x8f;
    bytes[word + 1] = 0xbf;
    bytes[word + 2] = 0xbf;
    const cbor::bytes_view input(bytes);
    for (std::size_t split = 0; split <= bytes.size(); ++split) {
        utf8_state state;
        BOOST_TEST_EQ(state.push_span(input.first(split)), split);
        BOOST_TEST_EQ(state.complete(), split < word || split >= word + 3);
        BOOST_TEST_EQ(state.push_span({}), 0U);
        BOOST_TEST_EQ(state.push_span(input.subspan(split)), bytes.size() - split);
        BOOST_TEST(state.complete());
    }

    // A pending continuation must reject even a full word of otherwise skippable ASCII.
    constexpr std::array<std::uint8_t, word> ascii{};
    for (std::size_t split = word; split < word + 3; ++split) {
        utf8_state state;
        BOOST_TEST_EQ(state.push_span(input.first(split)), split);
        BOOST_TEST(!state.complete());
        BOOST_TEST_EQ(state.push_span(ascii), 0U);
        BOOST_TEST(!state.complete());
    }
}

void restricted_continuations() {
    // Reject overlong forms, surrogates and values beyond the Unicode maximum.
    constexpr auto invalid = std::to_array<std::array<std::uint8_t, 2>>({
        {0xe0, 0x9f},
        {0xed, 0xa0},
        {0xf0, 0x8f},
        {0xf4, 0x90},
    });
    for (auto const& pair : invalid) {
        utf8_state whole;
        BOOST_TEST_EQ(whole.push_span(pair), 1U);
        utf8_state split;
        const cbor::bytes_view input(pair);
        BOOST_TEST_EQ(split.push_span(input.first(1)), 1U);
        BOOST_TEST(!split.complete());
        BOOST_TEST_EQ(split.push_span(input.last(1)), 0U);
        BOOST_TEST(!split.complete());
    }
}

}  // namespace

int main() {
    preparation_and_reset();
    one_charge_for_a_fragmented_head();
    terminal_string_at_maximum_depth();
    ascii_words_and_tails();
    scalar_boundaries();
    restricted_continuations();
    return boost::report_errors();
}
