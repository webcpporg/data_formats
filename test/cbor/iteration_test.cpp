// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/view.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace cbor = webcpp::data_formats::cbor;
namespace views = cbor::views;

namespace {

void deferred_errors_are_values_then_end() {
    // Scenario: deferred errors are values then end.
    // Given a container with a malformed later child.
    // When iterate and copy traversal positions.
    // Then the error is yielded once and copies advance independently.

    // Scenario A01: repeated dereference caches the error and increment consumes it once.
    constexpr std::array<std::uint8_t, 4> bytes{0x83, 1, 2, 0x18};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto array = document->root().as_array();
    if (!BOOST_TEST(array.has_value())) {
        return;
    }
    auto iterator = array->begin();
    auto const copy = iterator;
    const auto first = *iterator;
    if (!BOOST_TEST(first.has_value())) {
        return;
    }
    BOOST_TEST_EQ(*first->as_uint64(), 1U);
    ++iterator;
    BOOST_TEST_EQ(*(*iterator)->as_uint64(), 2U);
    BOOST_TEST_EQ(*(*copy)->as_uint64(), 1U);
    ++iterator;
    const auto failed = *iterator;
    const auto repeated = *iterator;
    if (!BOOST_TEST(failed.has_error()) || !BOOST_TEST(repeated.has_error())) {
        return;
    }
    BOOST_TEST(failed.error().code == cbor::errc::unexpected_eof);
    BOOST_TEST_EQ(*failed.error().offset, 4U);
    BOOST_TEST_EQ(*failed.error().item_offset, 3U);
    BOOST_TEST_EQ(*repeated.error().offset, 4U);
    ++iterator;
    BOOST_TEST(iterator == array->end());
    BOOST_TEST_EQ(*first->as_uint64(), 1U);
}

void skipping_nested_failures_does_not_become_end() {
    // Scenario: skipping nested failures does not become end.
    // Given a malformed nested subtree.
    // When advance without inspecting its descendants.
    // Then the skipped error remains observable instead of becoming normal end.

    // Scenario A02: traversing and skipping a malformed child independently find the failure.
    constexpr std::array<std::uint8_t, 3> bytes{0x82, 0x81, 0x18};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto array = document->root().as_array();
    if (!BOOST_TEST(array.has_value())) {
        return;
    }
    auto iterator = array->begin();
    const auto child = *iterator;
    if (!BOOST_TEST(child.has_value())) {
        return;
    }
    const auto inner = child->as_array();
    if (!BOOST_TEST(inner.has_value())) {
        return;
    }
    const auto failure = *inner->begin();
    if (BOOST_TEST(failure.has_error())) {
        BOOST_TEST_EQ(*failure.error().offset, 3U);
        BOOST_TEST_EQ(*failure.error().item_offset, 2U);
        BOOST_TEST_EQ(failure.error().path_size, 2U);
    }
    ++iterator;
    BOOST_TEST(iterator != array->end());
    const auto skipped = *iterator;
    if (BOOST_TEST(skipped.has_error())) {
        BOOST_TEST_EQ(*skipped.error().offset, 3U);
        BOOST_TEST_EQ(*skipped.error().item_offset, 2U);
    }
}

void conversion_does_not_poison_and_sequences_preserve_framing() {
    // Scenario: conversion does not poison and sequences preserve framing.
    // Given valid items with incompatible scalar access and sequence input.
    // When attempt conversion and traverse explicit sequence roots.
    // Then conversion errors leave traversal usable and framing remains explicit.

    // Scenario A03: a conversion error has no traversal side effect.
    constexpr std::array<std::uint8_t, 4> bytes{0x82, 0x61, 'a', 1};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto array = document->root().as_array();
    if (!BOOST_TEST(array.has_value())) {
        return;
    }
    auto iterator = array->begin();
    const auto first = *iterator;
    if (!BOOST_TEST(first.has_value())) {
        return;
    }
    BOOST_TEST(first->as_uint64().has_error());
    ++iterator;
    BOOST_TEST_EQ(*(*iterator)->as_uint64(), 1U);
    ++iterator;
    BOOST_TEST(iterator == array->end());

    // Scenario A04: concatenated roots and empty sequences have explicit semantics.
    constexpr std::array<std::uint8_t, 2> sequence{1, 2};
    std::size_t count = 0;
    for (auto value : views::sequence(sequence)) {
        if (!BOOST_TEST(value.has_value())) {
            return;
        }
        BOOST_TEST_EQ(*value->as_uint64(), count + 1);
        ++count;
    }
    BOOST_TEST_EQ(count, 2U);
    auto const empty = views::sequence(cbor::bytes_view{});
    BOOST_TEST(empty.begin() == empty.end());
    auto const invalid = views::sequence(cbor::bytes_view{}, {.max_depth = 65});
    auto fault = invalid.begin();
    BOOST_TEST(fault != invalid.end());
    BOOST_TEST((*fault).has_error());
    ++fault;
    BOOST_TEST(fault == invalid.end());
}

void maps_preserve_duplicate_keys_and_require_complete_pairs() {
    // Scenario: maps preserve duplicate keys and require complete pairs.
    // Given repeated map keys and an incomplete key/value pair.
    // When traverse encoded entries.
    // Then duplicates stay in wire order and an incomplete pair fails.

    // Scenario A05: no partial map entry is published when its value is missing.
    constexpr std::array<std::uint8_t, 4> missing{0xbf, 0x61, 'a', 0xff};
    const auto document = views::read(missing);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto map = document->root().as_map();
    if (!BOOST_TEST(map.has_value())) {
        return;
    }
    const auto failure = *map->begin();
    if (BOOST_TEST(failure.has_error())) {
        BOOST_TEST(failure.error().code == cbor::errc::unexpected_break);
        BOOST_TEST(failure.error().path[0].kind == cbor::path_kind::map_value);
        BOOST_TEST_EQ(failure.error().path[0].index, 0U);
    }
    // Scenario A08: duplicate entries remain separate ordered entries in the core.
    constexpr std::array<std::uint8_t, 7> duplicate{0xa2, 0x61, 'a', 1, 0x61, 'a', 2};
    const auto duplicates = views::read(duplicate);
    if (!BOOST_TEST(duplicates.has_value())) {
        return;
    }
    const auto entries = duplicates->root().as_map();
    if (!BOOST_TEST(entries.has_value())) {
        return;
    }
    std::uint64_t value = 1;
    for (auto entry : entries->entries()) {
        if (!BOOST_TEST(entry.has_value())) {
            return;
        }
        BOOST_TEST_EQ(*entry->value.as_uint64(), value++);
    }
    BOOST_TEST_EQ(value, 3U);
}

void strings_are_chunked_and_copy_is_transactional() {
    // Scenario: strings are chunked and copy is transactional.
    // Given fragmented strings and bounded destination storage.
    // When iterate chunks and request copies.
    // Then chunks preserve content and a short copy leaves output unchanged.

    // Scenario A09: encoded chunks remain distinct and copy concatenates validated payloads.
    constexpr std::array<std::uint8_t, 7> bytes{0x7f, 0x61, 'a', 0x62, 0xc3, 0xa9, 0xff};
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto text = document->root().as_text();
    if (!BOOST_TEST(text.has_value())) {
        return;
    }
    const auto contiguous = text->contiguous();
    if (BOOST_TEST(contiguous.has_error())) {
        BOOST_TEST(contiguous.error().code == cbor::errc::non_contiguous);
    }
    std::size_t chunks = 0;
    for (auto const chunk : text->chunks()) {
        if (!BOOST_TEST(chunk.has_value())) {
            return;
        }
        ++chunks;
    }
    BOOST_TEST_EQ(chunks, 2U);
    std::array<char, 3> output{};
    const auto copied = text->copy_to(output);
    if (BOOST_TEST(copied.has_value())) {
        BOOST_TEST_EQ(*copied, 3U);
        BOOST_TEST_EQ(std::string_view(output.data(), output.size()), "a\xc3\xa9");
    }
    std::array<char, 2> small{'x', 'y'};
    const auto capacity = text->copy_to(small);
    BOOST_TEST(capacity.has_error());
    BOOST_TEST_EQ(small[0], 'x');
    BOOST_TEST_EQ(small[1], 'y');

    // A Unicode scalar cannot cross encoded chunk boundaries.
    constexpr std::array<std::uint8_t, 6> invalid{0x7f, 0x61, 0xc3, 0x61, 0xa9, 0xff};
    const auto bad = views::read(invalid);
    if (!BOOST_TEST(bad.has_value())) {
        return;
    }
    const auto bad_text = bad->root().as_text();
    if (!BOOST_TEST(bad_text.has_value())) {
        return;
    }
    output.fill('x');
    const auto rejected = bad_text->copy_to(output);
    if (BOOST_TEST(rejected.has_error())) {
        BOOST_TEST(rejected.error().code == cbor::errc::invalid_utf8);
    }
    BOOST_TEST_EQ(output[0], 'x');
    BOOST_TEST_EQ(output[1], 'x');
    BOOST_TEST_EQ(output[2], 'x');
}

void a_long_valid_view_borrows_the_exact_payload() {
    std::array<std::uint8_t, 66> bytes{};
    bytes.fill('x');
    bytes[0] = 0x78;
    bytes[1] = 64;
    bytes[17] = 0xc3;
    bytes[18] = 0xa9;
    bytes.back() = 0;
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto text = document->root().as_text();
    if (!BOOST_TEST(text.has_value())) {
        return;
    }
    const auto part = text->contiguous();
    if (!BOOST_TEST(part.has_value())) {
        return;
    }
    BOOST_TEST(static_cast<void const*>(part->data()) == cbor::bytes_view(bytes).subspan(2).data());
    BOOST_TEST_EQ(part->size(), 64U);
    std::array<char, 64> output{};
    const auto copied = text->copy_to(output);
    if (BOOST_TEST(copied.has_value())) {
        BOOST_TEST_EQ(*copied, output.size());
        BOOST_TEST_EQ(std::string_view(output.data(), output.size()), *part);
    }
}

void text_views_report_the_first_bad_byte_in_a_long_payload() {
    // A tagged text string starts at byte zero. Its unaligned payload starts at byte three.
    constexpr std::size_t payload = 3;
    std::array<std::uint8_t, payload + 64> bytes{};
    bytes.fill('x');
    bytes[0] = 0xc1;
    bytes[1] = 0x78;
    bytes[2] = 64;
    for (std::size_t i = payload; i < bytes.size(); ++i) {
        auto malformed = bytes;
        malformed[i] = 0xff;
        malformed.back() = 0x80;
        const auto document = views::read(malformed);
        if (!BOOST_TEST(document.has_value())) {
            return;
        }
        const auto text = document->root().as_text();
        if (!BOOST_TEST(text.has_value())) {
            return;
        }
        const auto part = text->contiguous();
        if (!BOOST_TEST(part.has_error())) {
            return;
        }
        BOOST_TEST(part.error().code == cbor::errc::invalid_utf8);
        BOOST_TEST(part.error().stage == cbor::error_stage::text);
        BOOST_TEST(part.error().offset == i);
        BOOST_TEST(part.error().item_offset == 0U);
    }
}

void a_late_chunk_failure_preserves_the_copy_destination() {
    // An incomplete scalar ends the second encoded chunk after two full words of ASCII.
    std::array<std::uint8_t, 22> bytes{};
    bytes.fill('a');
    bytes[0] = 0x7f;
    bytes[1] = 0x61;
    bytes[3] = 0x71;
    bytes[20] = 0xc3;
    bytes[21] = 0xff;
    const auto document = views::read(bytes);
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    const auto text = document->root().as_text();
    if (!BOOST_TEST(text.has_value())) {
        return;
    }
    std::array<char, 18> out{};
    out.fill('z');
    const auto before = out;
    const auto copied = text->copy_to(out);
    BOOST_TEST(out == before);
    if (!BOOST_TEST(copied.has_error())) {
        return;
    }
    const auto error = copied.error();
    BOOST_TEST(error.code == cbor::errc::invalid_utf8);
    BOOST_TEST(error.stage == cbor::error_stage::text);
    BOOST_TEST(error.offset == 21U);
    BOOST_TEST(error.item_offset == 3U);
    if (BOOST_TEST_EQ(error.path_size, 1U)) {
        BOOST_TEST(error.path[0].kind == cbor::path_kind::string_chunk);
        BOOST_TEST_EQ(error.path[0].index, 1U);
    }
}

void empty_strings_have_precise_logical_chunk_counts() {
    // Scenario: empty strings have precise logical chunk counts.
    // Given definite and indefinite empty strings.
    // When enumerate their chunks.
    // Then logical chunk counts match the encoded form.

    constexpr std::array<std::uint8_t, 1> definite{0x60};
    constexpr std::array<std::uint8_t, 2> indefinite{0x7f, 0xff};
    const auto one = views::read(definite);
    const auto zero = views::read(indefinite);
    if (!BOOST_TEST(one.has_value()) || !BOOST_TEST(zero.has_value())) {
        return;
    }
    const auto one_text = one->root().as_text();
    const auto zero_text = zero->root().as_text();
    if (!BOOST_TEST(one_text.has_value()) || !BOOST_TEST(zero_text.has_value())) {
        return;
    }
    std::size_t count = 0;
    for (auto chunk : one_text->chunks()) {
        if (!BOOST_TEST(chunk.has_value())) {
            return;
        }
        BOOST_TEST(chunk->empty());
        ++count;
    }
    BOOST_TEST_EQ(count, 1U);
    BOOST_TEST(zero_text->chunks().begin() == zero_text->chunks().end());
}

}  // namespace

int main() {
    deferred_errors_are_values_then_end();
    skipping_nested_failures_does_not_become_end();
    conversion_does_not_poison_and_sequences_preserve_framing();
    maps_preserve_duplicate_keys_and_require_complete_pairs();
    strings_are_chunked_and_copy_is_transactional();
    a_long_valid_view_borrows_the_exact_payload();
    text_views_report_the_first_bad_byte_in_a_long_payload();
    a_late_chunk_failure_preserves_the_copy_destination();
    empty_strings_have_precise_logical_chunk_counts();
    return boost::report_errors();
}
