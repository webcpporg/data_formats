// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/encoder.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;

namespace {

void the_first_output_failure_is_sticky_until_explicit_reset() {
    // Scenario: the first output failure is sticky until explicit reset.
    // Given a span sink too small for a later write.
    // When continue after output failure and reset with new storage.
    // Then the first failure is retained and only reset starts a new operation.

    // Scenario A12: every operation after the first failure leaves output unchanged.
    std::array<std::uint8_t, 1> small{0xaa};
    cbor::bytes_encoder encoder{cbor::span_sink(small)};
    const auto failed = encoder.unsigned_integer(24);
    if (!BOOST_TEST(failed.has_error())) {
        return;
    }
    BOOST_TEST(failed.error().code == cbor::errc::output_too_small);
    BOOST_TEST_EQ(small[0], 0xaaU);
    BOOST_TEST_EQ(encoder.bytes_written(), 0U);
    const auto next = encoder.null();
    const auto finished = encoder.finish();
    if (BOOST_TEST(next.has_error())) {
        BOOST_TEST(next.error().code == failed.error().code);
    }
    if (BOOST_TEST(finished.has_error())) {
        BOOST_TEST(finished.error().code == failed.error().code);
    }
    BOOST_TEST_EQ(small[0], 0xaaU);
    std::array<std::uint8_t, 2> output{};
    encoder.reset(cbor::span_sink(output));
    BOOST_TEST_EQ(encoder.bytes_written(), 0U);
    BOOST_TEST(encoder.unsigned_integer(24).has_value());
    const auto complete = encoder.finish();
    if (BOOST_TEST(complete.has_value())) {
        BOOST_TEST_EQ(*complete, 2U);
    }
    BOOST_TEST_EQ(output[0], 0x18U);
    BOOST_TEST_EQ(output[1], 0x18U);
}

void containers_tags_and_completion_require_balanced_state() {
    // Scenario: containers tags and completion require balanced state.
    // Given nested containers, pending tags and wrong close operations.
    // When write roots and request completion.
    // Then only a balanced single root finishes successfully.

    std::array<std::uint8_t, 16> output{};
    cbor::bytes_encoder encoder{cbor::span_sink(output)};
    BOOST_TEST(encoder.begin_array(2).has_value());
    BOOST_TEST(encoder.unsigned_integer(1).has_value());
    BOOST_TEST(encoder.unsigned_integer(24).has_value());
    BOOST_TEST(encoder.end_array().has_value());
    const auto complete = encoder.finish();
    if (!BOOST_TEST(complete.has_value())) {
        return;
    }
    BOOST_TEST_EQ(*complete, 4U);
    BOOST_TEST_EQ(output[0], 0x82U);
    BOOST_TEST_EQ(output[1], 0x01U);
    BOOST_TEST_EQ(output[2], 0x18U);
    BOOST_TEST_EQ(output[3], 0x18U);
    BOOST_TEST(encoder.finish().has_value());
    const auto after = encoder.null();
    if (BOOST_TEST(after.has_error())) {
        BOOST_TEST(after.error().code == cbor::errc::invalid_state);
    }

    encoder.reset(cbor::span_sink(output));
    BOOST_TEST(encoder.begin_map(1).has_value());
    BOOST_TEST(encoder.unsigned_integer(1).has_value());
    const auto odd = encoder.end_map();
    if (BOOST_TEST(odd.has_error())) {
        BOOST_TEST(odd.error().code == cbor::errc::invalid_state);
    }
    encoder.reset(cbor::span_sink(output));
    BOOST_TEST(encoder.tag(0).has_value());
    BOOST_TEST(encoder.finish().has_error());
    encoder.reset(cbor::span_sink(output));
    BOOST_TEST(encoder.begin_array(1).has_value());
    BOOST_TEST(encoder.end_map().has_error());
}

void streaming_strings_validate_transport_and_encoded_chunk_boundaries() {
    // Scenario: streaming strings validate transport and encoded chunk boundaries.
    // Given text and byte strings written in fragments.
    // When split transport payload and encoded chunks.
    // Then UTF-8 state crosses transport writes but never an encoded chunk boundary.

    std::array<std::uint8_t, 16> output{};
    cbor::bytes_encoder encoder{cbor::span_sink(output)};
    BOOST_TEST(encoder.begin_text(2).has_value());
    BOOST_TEST(encoder.text_part("\xc3").has_value());
    BOOST_TEST(encoder.text_part("\xa9").has_value());
    BOOST_TEST(encoder.end_text().has_value());
    const auto complete = encoder.finish();
    if (BOOST_TEST(complete.has_value())) {
        BOOST_TEST_EQ(*complete, 3U);
    }
    BOOST_TEST_EQ(output[0], 0x62U);
    BOOST_TEST_EQ(output[1], 0xc3U);
    BOOST_TEST_EQ(output[2], 0xa9U);

    encoder.reset(cbor::span_sink(output));
    BOOST_TEST(encoder.begin_text(cbor::indefinite).has_value());
    BOOST_TEST(encoder.begin_text_chunk(1).has_value());
    BOOST_TEST(encoder.text_part("\xc3").has_value());
    const auto bad_chunk = encoder.end_text_chunk();
    if (BOOST_TEST(bad_chunk.has_error())) {
        BOOST_TEST(bad_chunk.error().code == cbor::errc::invalid_utf8);
    }
    const auto before = output;
    BOOST_TEST(encoder.text_chunk("x").has_error());
    BOOST_TEST(output == before);

    encoder.reset(cbor::span_sink(output));
    BOOST_TEST(encoder.begin_text(cbor::indefinite).has_value());
    BOOST_TEST(encoder.text_chunk("a").has_value());
    BOOST_TEST(encoder.text_chunk("b").has_value());
    BOOST_TEST(encoder.end_text().has_value());
    const auto indefinite = encoder.finish();
    if (BOOST_TEST(indefinite.has_value())) {
        BOOST_TEST_EQ(*indefinite, 6U);
    }
    constexpr std::array<std::uint8_t, 6> expected{0x7f, 0x61, 'a', 0x61, 'b', 0xff};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        BOOST_TEST_EQ(output[i], expected[i]);
    }
}

void every_transport_split_preserves_long_text() {
    // A four-byte scalar straddles the second word. The wire header is independent of the split.
    constexpr std::string_view text = "0123456789abcde\xf0\x9f\x8c\x80-0123456789abcdef";
    static_assert(text.size() == 36);
    for (std::size_t split = 0; split <= text.size(); ++split) {
        std::array<std::uint8_t, 38> output{};
        cbor::bytes_encoder encoder{cbor::span_sink(output)};
        BOOST_TEST(encoder.begin_text(text.size()).has_value());
        BOOST_TEST(encoder.text_part(text.substr(0, split)).has_value());
        BOOST_TEST(encoder.text_part(text.substr(split)).has_value());
        BOOST_TEST(encoder.end_text().has_value());
        BOOST_TEST(encoder.finish().has_value());
        BOOST_TEST_EQ(encoder.bytes_written(), output.size());
        BOOST_TEST_EQ(output[0], 0x78U);
        BOOST_TEST_EQ(output[1], 36U);
        for (std::size_t i = 0; i < text.size(); ++i) {
            BOOST_TEST_EQ(output[i + 2], static_cast<std::uint8_t>(text[i]));
        }
    }
}

void raw_half_bits_and_integer_boundaries_are_preserved() {
    // Scenario: raw half bits and integer boundaries are preserved.
    // Given all binary16 payloads and integer boundary values.
    // When encode with the general profile.
    // Then literal bit patterns and full wire arguments are preserved.

    std::array<std::uint8_t, 9> output{};
    cbor::bytes_encoder encoder{cbor::span_sink(output)};
    for (std::uint32_t bits = 0; bits < 65536; ++bits) {
        encoder.reset(cbor::span_sink(output));
        BOOST_TEST(encoder.floating_point({cbor::float_width::binary16, bits}).has_value());
        const auto written = encoder.finish();
        if (!BOOST_TEST(written.has_value())) {
            return;
        }
        BOOST_TEST_EQ(*written, 3U);
        BOOST_TEST_EQ(output[0], 0xf9U);
        BOOST_TEST_EQ(output[1], bits >> 8U);
        BOOST_TEST_EQ(output[2], bits & 0xffU);
    }
    encoder.reset(cbor::span_sink(output));
    BOOST_TEST(encoder.negative_integer(UINT64_MAX).has_value());
    const auto minimum = encoder.finish();
    if (BOOST_TEST(minimum.has_value())) {
        BOOST_TEST_EQ(*minimum, 9U);
    }
    BOOST_TEST_EQ(output[0], 0x3bU);
    for (std::size_t i = 1; i < 9; ++i) {
        BOOST_TEST_EQ(output[i], 0xffU);
    }
}

void counting_and_sink_errors_do_not_silently_truncate() {
    // Scenario: counting and sink errors do not silently truncate.
    // Given a counting sink and explicit sink failures.
    // When measure and write output under bounds.
    // Then counts are exact and failures are returned without silent truncation.

    cbor::basic_encoder<cbor::counting_sink> encoder(cbor::counting_sink{});
    BOOST_TEST(encoder.begin_array(2).has_value());
    BOOST_TEST(encoder.text("ab").has_value());
    BOOST_TEST(encoder.boolean(true).has_value());
    BOOST_TEST(encoder.end_array().has_value());
    const auto count = encoder.finish();
    if (BOOST_TEST(count.has_value())) {
        BOOST_TEST_EQ(*count, 5U);
    }

    std::array<std::uint8_t, 4> output{};
    cbor::bytes_encoder invalid{cbor::span_sink(output)};
    const auto simple = invalid.simple(20);
    if (BOOST_TEST(simple.has_error())) {
        BOOST_TEST(simple.error().code == cbor::errc::invalid_simple_value);
    }
    BOOST_TEST_EQ(invalid.bytes_written(), 0U);
}

/** A sink that records which writes were borrowed. */
struct borrow_log {
    std::vector<std::size_t>* copied{};
    std::vector<std::size_t>* borrowed{};

    [[nodiscard]] cbor::result<void> write(cbor::bytes_view bytes) const {
        copied->push_back(bytes.size());
        return {};
    }

    [[nodiscard]] cbor::result<void> write_borrowed(cbor::bytes_view bytes) const {
        borrowed->push_back(bytes.size());
        return {};
    }
};

static_assert(cbor::borrowing_sink_for<borrow_log, cbor::default_traits>);
static_assert(!cbor::borrowing_sink_for<cbor::span_sink, cbor::default_traits>);

void a_rejected_part_never_reaches_the_sink(std::string_view prefix, std::string_view part) {
    std::vector<std::size_t> copied;
    std::vector<std::size_t> borrowed;
    cbor::basic_encoder<borrow_log> encoder(borrow_log{.copied = &copied, .borrowed = &borrowed});
    BOOST_TEST(encoder.begin_array(2).has_value());
    BOOST_TEST(encoder.null().has_value());
    BOOST_TEST(encoder.begin_text(cbor::indefinite).has_value());
    BOOST_TEST(encoder.text_chunk("x").has_value());
    BOOST_TEST(encoder.begin_text_chunk(prefix.size() + part.size()).has_value());
    BOOST_TEST(encoder.text_part(prefix).has_value());
    const auto written = encoder.bytes_written();
    const auto headers = copied.size();
    const auto fragments = borrowed.size();
    const auto failed = encoder.text_part(part);
    if (!BOOST_TEST(failed.has_error())) {
        return;
    }
    const auto error = failed.error();
    BOOST_TEST(error.code == cbor::errc::invalid_utf8);
    BOOST_TEST(error.stage == cbor::error_stage::text);
    BOOST_TEST(!error.offset && !error.item_offset);
    if (BOOST_TEST_EQ(error.path_size, 2U)) {
        BOOST_TEST(error.path[0].kind == cbor::path_kind::array_element);
        BOOST_TEST_EQ(error.path[0].index, 1U);
        BOOST_TEST(error.path[1].kind == cbor::path_kind::string_chunk);
        BOOST_TEST_EQ(error.path[1].index, 1U);
    }
    const auto repeated = encoder.text_part("a");
    if (BOOST_TEST(repeated.has_error())) {
        BOOST_TEST(repeated.error().code == error.code);
    }
    BOOST_TEST_EQ(encoder.bytes_written(), written);
    BOOST_TEST_EQ(copied.size(), headers);
    BOOST_TEST_EQ(borrowed.size(), fragments);
}

void completion_and_borrowed_payload_are_observable() {
    // Scenario: completion and borrowed payload are observable.
    // Given a sink that can borrow payload.
    // When a root is written, finished, misused and reset.
    // Then only caller string payload is borrowed and done reports a complete root.

    std::vector<std::size_t> copied;
    std::vector<std::size_t> borrowed;
    cbor::basic_encoder<borrow_log> encoder(borrow_log{.copied = &copied, .borrowed = &borrowed});
    BOOST_TEST(!encoder.done());
    BOOST_TEST(encoder.begin_array(3).has_value());
    BOOST_TEST(encoder.text("abc").has_value());
    std::array<std::uint8_t, 2> const payload{1, 2};
    BOOST_TEST(encoder.bytes(payload).has_value());
    BOOST_TEST(encoder.unsigned_integer(500).has_value());
    BOOST_TEST(!encoder.done());
    BOOST_TEST(encoder.end_array().has_value());
    BOOST_TEST(encoder.done());
    // Headers are copied; the caller's text and bytes are lent.
    BOOST_TEST((borrowed == std::vector<std::size_t>{3, 2}));
    BOOST_TEST((copied == std::vector<std::size_t>{1, 1, 1, 3}));
    BOOST_TEST(encoder.finish().has_value());
    BOOST_TEST(encoder.done());
    // A failure clears done until reset.
    BOOST_TEST(!encoder.null().has_value());
    BOOST_TEST(!encoder.done());
    encoder.reset(borrow_log{.copied = &copied, .borrowed = &borrowed});
    BOOST_TEST(!encoder.done());
    BOOST_TEST(encoder.null().has_value());
    BOOST_TEST(encoder.done());
    // A span sink copies everything and reports the same completion.
    std::array<std::uint8_t, 4> out{};
    cbor::bytes_encoder copying{cbor::span_sink(out)};
    BOOST_TEST(copying.text("ab").has_value());
    BOOST_TEST(copying.done());
}

#ifndef WEBCPP_DATA_FORMATS_CBOR_NO_EXCEPTIONS
// A caller catching a payload exception must not be able to complete a
// truncated root by writing an unrelated scalar after the string header.
struct throwing_sink {
    cbor::span_sink output;

    cbor::result<void> write(cbor::bytes_view bytes) {
        if (output.bytes_written() == 1 && bytes.size() == 2) {
            throw std::bad_alloc{};
        }
        return output.write(bytes);
    }
};

void interrupted_strings_keep_the_open_frame() {
    std::array<std::uint8_t, 8> output{};
    for (bool const text : {true, false}) {
        cbor::basic_encoder<throwing_sink> encoder{throwing_sink{cbor::span_sink(output)}};
        try {
            std::array<std::uint8_t, 2> const payload{0x41, 0x42};
            static_cast<void>(text ? encoder.text("AB") : encoder.bytes(payload));
            BOOST_ERROR("expected a payload exception");
        } catch (std::bad_alloc const&) {
            BOOST_TEST_EQ(encoder.bytes_written(), 1U);
        }
        auto const write = encoder.unsigned_integer(0);
        if (BOOST_TEST(!write)) {
            BOOST_TEST(write.error().code == cbor::errc::invalid_state);
        }
        BOOST_TEST(!encoder.finish());
    }
}
#endif

void whole_byte_keys_match_streamed_keys() {
    std::array<std::uint8_t, 2> const key{0x80, 0xff};
    for (auto const profile : {
             cbor::encoding_profile::rfc8949_core_deterministic,
             cbor::encoding_profile::rfc8949_length_first,
         }) {
        std::array<std::uint8_t, 16> a{};
        auto b = a;
        auto keys_a = a;
        auto keys_b = b;
        cbor::encode_options const options{.profile = profile};
        cbor::bytes_encoder whole{cbor::span_sink(a), options, cbor::encoding_workspace{keys_a}};
        cbor::bytes_encoder parts{cbor::span_sink(b), options, cbor::encoding_workspace{keys_b}};
        BOOST_TEST(whole.begin_map(2) && parts.begin_map(2));
        BOOST_TEST(whole.bytes(key));
        BOOST_TEST(parts.begin_bytes(key.size()) && parts.bytes_part(key) && parts.end_bytes());
        BOOST_TEST(whole.null() && parts.null());
        auto const result = whole.bytes(key);
        BOOST_TEST(parts.begin_bytes(key.size()) && parts.bytes_part(key));
        auto const streamed = parts.end_bytes();
        if (BOOST_TEST(!result && !streamed)) {
            BOOST_TEST(result.error().code == cbor::errc::non_deterministic_encoding);
            BOOST_TEST(result.error().code == streamed.error().code);
            BOOST_TEST(result.error().stage == streamed.error().stage);
        }
        BOOST_TEST_EQ(whole.bytes_written(), parts.bytes_written());
        BOOST_TEST(a == b);
        BOOST_TEST(keys_a == keys_b);
    }
}

// The one-call path must preserve the streamed error, even when the payload
// is incomplete and writing that payload would exhaust the output first.
void whole_strings_match_one_streamed_part() {
    using namespace std::string_view_literals;
    for (auto const text : {""sv, "hello"sv, "\xc3\xa9"sv, "a\xff"sv, "\xe2\x82"sv}) {
        for (std::size_t limit = 1; limit <= text.size() + 3; ++limit) {
            std::array<std::uint8_t, 12> a{};
            auto b = a;
            cbor::encode_options const options{.max_output_bytes = limit};
            cbor::bytes_encoder whole{cbor::span_sink(a), options};
            cbor::bytes_encoder parts{cbor::span_sink(b), options};
            BOOST_TEST(whole.begin_array(1).has_value());
            BOOST_TEST(parts.begin_array(1).has_value());
            auto const result = whole.text(text);
            auto streamed = parts.begin_text(text.size());
            if (streamed) {
                streamed = parts.text_part(text);
            }
            if (streamed) {
                streamed = parts.end_text();
            }
            BOOST_TEST_EQ(result.has_value(), streamed.has_value());
            BOOST_TEST_EQ(whole.bytes_written(), parts.bytes_written());
            BOOST_TEST(a == b);
            if (result && streamed) {
                BOOST_TEST(whole.end_array() && parts.end_array());
                BOOST_TEST(whole.finish() && parts.finish());
            } else if (!result && !streamed) {
                auto const& error = result.error();
                BOOST_TEST(error.code == streamed.error().code);
                BOOST_TEST(error.stage == streamed.error().stage);
                BOOST_TEST_EQ(error.path_size, 1U);
                BOOST_TEST(error.path[0].kind == cbor::path_kind::array_element);
                BOOST_TEST_EQ(error.path[0].index, 0U);
                auto const failed = whole.finish();
                BOOST_TEST(!failed && failed.error().code == error.code);
            }
        }
    }
}

}  // namespace

int main() {
    whole_strings_match_one_streamed_part();
    whole_byte_keys_match_streamed_keys();
#ifndef WEBCPP_DATA_FORMATS_CBOR_NO_EXCEPTIONS
    interrupted_strings_keep_the_open_frame();
#endif
    the_first_output_failure_is_sticky_until_explicit_reset();
    containers_tags_and_completion_require_balanced_state();
    streaming_strings_validate_transport_and_encoded_chunk_boundaries();
    every_transport_split_preserves_long_text();
    a_rejected_part_never_reaches_the_sink("x", "0123456789abcdef\xff");
    a_rejected_part_never_reaches_the_sink("\xc3", "0123456789abcdef");
    raw_half_bits_and_integer_boundaries_are_preserved();
    counting_and_sink_errors_do_not_silently_truncate();
    completion_and_borrowed_payload_are_observable();
    return boost::report_errors();
}
