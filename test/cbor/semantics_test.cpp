// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <string_view>
#include <vector>
#include <webcpp/data_formats/cbor/validate.hpp>
#include <webcpp/data_formats/cbor/views/semantic.hpp>

namespace {
namespace cbor = webcpp::data_formats::cbor;

// Given structurally valid values, semantic checks apply only when explicitly
// selected.
void known_tags() {
    // Scenario: known tags.
    // Given supported and unknown tagged literal values.
    // When validate with known-tag checking enabled and disabled.
    // Then supported shapes are enforced and unknown tags remain opaque.

    cbor::validation_options semantics;
    semantics.known_tags = true;
    const std::array<std::uint8_t, 2> date_number{0xc0, 0x00};
    const std::array<std::uint8_t, 2> epoch_null{0xc1, 0xf6};
    const std::array<std::uint8_t, 2> positive_text{0xc2, 0x60};
    const std::array<std::uint8_t, 2> negative_array{0xc3, 0x80};
    const std::array<std::uint8_t, 2> fraction_empty{0xc4, 0x80};
    const std::array<std::uint8_t, 2> bigfloat_empty{0xc5, 0x80};
    const std::array<std::uint8_t, 4> epoch_decimal{0xc1, 0xc4, 0x82, 0};
    const std::array<std::uint8_t, 5> epoch_decimal_complete{0xc1, 0xc4, 0x82, 0, 1};
    const auto invalid = std::to_array<cbor::bytes_view>({
        date_number,
        epoch_null,
        positive_text,
        negative_array,
        fraction_empty,
        bigfloat_empty,
        epoch_decimal_complete,
    });
    for (auto const input : invalid) {
        BOOST_TEST(cbor::views::validate(input).has_value());
        auto const result = cbor::views::validate(input, cbor::read_options(), semantics);
        BOOST_TEST(!result);
        if (!result) {
            BOOST_TEST(result.error().code ==
                       cbor::make_error_code(cbor::errc::invalid_tag_content));
        }
    }
    static_cast<void>(epoch_decimal);
    const std::array<std::uint8_t, 4> unknown{0xd9, 0x03, 0xe8, 0xf6};
    const std::array<std::uint8_t, 4> fraction{0xc4, 0x82, 0x21, 0x01};
    const std::array<std::uint8_t, 3> bignum{0xc2, 0x41, 0x01};
    const std::array<std::uint8_t, 2> negative_epoch{0xc1, 0x20};
    const std::array<std::uint8_t, 4> nonfinite_epoch{0xc1, 0xf9, 0x7c, 0x00};
    for (auto const input : {
             cbor::bytes_view(unknown),
             cbor::bytes_view(fraction),
             cbor::bytes_view(bignum),
             cbor::bytes_view(negative_epoch),
             cbor::bytes_view(nonfinite_epoch),
         }) {
        BOOST_TEST(cbor::views::validate(input, cbor::read_options(), semantics).has_value());
    }
}

// Given textual keys with different chunk layouts, text equality is independent
// of encoding.
void duplicate_keys() {
    // Scenario: duplicate keys.
    // Given maps with text-equivalent or byte-identical keys.
    // When select each explicit key-equivalence policy.
    // Then duplicates are rejected only under the requested equivalence.

    const auto map = std::to_array<std::uint8_t>({
        0xa2,
        0x62,
        'a',
        'b',
        0,
        0x7f,
        0x61,
        'a',
        0x61,
        'b',
        0xff,
        1,
        0,
    });
    auto const input = cbor::bytes_view(map).first(12);
    cbor::validation_options checks;
    checks.unique_keys = cbor::key_equivalence::text;
    auto const duplicate = cbor::views::validate(input, cbor::read_options(), checks);
    BOOST_TEST(!duplicate);
    if (!duplicate) {
        BOOST_TEST(duplicate.error().code == cbor::make_error_code(cbor::errc::duplicate_key));
        BOOST_TEST_EQ(*duplicate.error().offset, 5U);
    }
    checks.unique_keys = cbor::key_equivalence::encoded;
    BOOST_TEST(cbor::views::validate(input, cbor::read_options(), checks).has_value());
    const std::array<std::uint8_t, 5> encoded_duplicate{0xa2, 0, 0, 0, 1};
    auto const encoded = cbor::views::validate(encoded_duplicate, cbor::read_options(), checks);
    BOOST_TEST(!encoded);
    if (!encoded) {
        BOOST_TEST(encoded.error().code == cbor::make_error_code(cbor::errc::duplicate_key));
    }
    checks.unique_keys = cbor::key_equivalence::text;
    auto const nontext = cbor::views::validate(encoded_duplicate, cbor::read_options(), checks);
    BOOST_TEST(!nontext);
    if (!nontext) {
        BOOST_TEST(nontext.error().code ==
                   cbor::make_error_code(cbor::errc::unsupported_representation));
    }
}

// Given fragmented embedded CBOR, diagnostics retain outer physical byte
// locations.
void embedded() {
    // Scenario: embedded.
    // Given contiguous and fragmented tag-24 payloads.
    // When validate embedded CBOR.
    // Then embedded failures retain physical source locations.

    cbor::validation_options checks;
    checks.known_tags = true;
    const std::array<std::uint8_t, 8> good{0xd8, 0x18, 0x5f, 0x41, 0x18, 0x41, 0x2a, 0xff};
    BOOST_TEST(cbor::views::validate(good, cbor::read_options(), checks).has_value());
    const std::array<std::uint8_t, 6> bad{0xd8, 0x18, 0x5f, 0x41, 0x18, 0xff};
    auto const truncated = cbor::views::validate(bad, cbor::read_options(), checks);
    BOOST_TEST(!truncated);
    if (!truncated) {
        BOOST_TEST(truncated.error().code == cbor::make_error_code(cbor::errc::unexpected_eof));
        BOOST_TEST_EQ(*truncated.error().offset, 5U);
        BOOST_TEST_EQ(*truncated.error().item_offset, 4U);
        BOOST_TEST_EQ(truncated.error().path_size, 1U);
        BOOST_TEST(truncated.error().path[0].kind == cbor::path_kind::embedded_item);
    }
    const std::array<std::uint8_t, 4> empty{0xd8, 0x18, 0x5f, 0xff};
    auto const absent = cbor::views::validate(empty, cbor::read_options(), checks);
    BOOST_TEST(!absent);
    if (!absent) {
        BOOST_TEST_EQ(*absent.error().offset, 3U);
    }
    const std::array<std::uint8_t, 7> nested{0xd8, 0x18, 0x44, 0xd8, 0x18, 0x41, 0x00};
    cbor::read_options limits;
    limits.max_depth = 1;
    auto const deep = cbor::views::validate(nested, limits, checks);
    BOOST_TEST(!deep);
    if (!deep) {
        BOOST_TEST(deep.error().code == cbor::make_error_code(cbor::errc::depth_limit));
    }
    limits.max_depth = 2;
    BOOST_TEST(cbor::views::validate(nested, limits, checks).has_value());
    const std::array<std::uint8_t, 5> trailing{0xd8, 0x18, 0x42, 0, 1};
    auto const extra = cbor::views::validate(trailing, cbor::read_options(), checks);
    BOOST_TEST(!extra);
    if (!extra) {
        BOOST_TEST(extra.error().code == cbor::make_error_code(cbor::errc::trailing_data));
    }
}

// Given semantic component views, integer conversion never rounds or narrows
// silently.
void components() {
    // Scenario: components.
    // Given exact bignum, decimal and bigfloat components.
    // When access typed semantic views.
    // Then components stay exact without floating-point conversion.

    const std::array<std::uint8_t, 5> input{0xc2, 0x43, 0x00, 0x01, 0x00};
    auto document = cbor::views::read(input);
    BOOST_TEST(document.has_value());
    if (!document) {
        return;
    }
    auto magnitude = cbor::views::as_bignum(document->root());
    BOOST_TEST(magnitude.has_value());
    if (!magnitude) {
        return;
    }
    auto value = magnitude->as_uint64();
    BOOST_TEST(value.has_value());
    if (value) {
        BOOST_TEST_EQ(*value, 256U);
    }
    const std::array<std::uint8_t, 5> decimal{0xc4, 0x82, 0x21, 0x18, 0x7b};
    auto fraction_document = cbor::views::read(decimal);
    BOOST_TEST(fraction_document.has_value());
    if (!fraction_document) {
        return;
    }
    auto fraction = cbor::views::as_decimal_fraction(fraction_document->root());
    BOOST_TEST(fraction.has_value());
    if (fraction) {
        BOOST_TEST_EQ(fraction->radix(), 10U);
        auto exponent = fraction->exponent().as_int64();
        auto mantissa = fraction->mantissa().as_uint64();
        BOOST_TEST(exponent.has_value());
        BOOST_TEST(mantissa.has_value());
        if (exponent) {
            BOOST_TEST_EQ(*exponent, -2);
        }
        if (mantissa) {
            BOOST_TEST_EQ(*mantissa, 123U);
        }
    }
}

// Given multiple levels of fragmented byte strings, nested errors still use
// physical offsets.
void nested_fragments() {
    // Scenario: nested fragments.
    // Given embedded CBOR nested inside fragmented byte strings.
    // When traverse semantic payloads under depth limits.
    // Then physical offsets and shared bounded depth remain correct.

    cbor::validation_options checks;
    checks.known_tags = true;
    const std::array<std::uint8_t, 20> good{
        0xd8, 0x18, 0x5f, 0x41, 0xd8, 0x41, 0x18, 0x41, 0x5f, 0x41,
        0x41, 0x41, 0x18, 0x41, 0x41, 0x41, 0x2a, 0x41, 0xff, 0xff,
    };
    BOOST_TEST(cbor::views::validate(good, cbor::read_options(), checks).has_value());
    const std::array<std::uint8_t, 16> bad{
        0xd8, 0x18, 0x5f, 0x41, 0xd8, 0x41, 0x18, 0x41,
        0x5f, 0x41, 0x41, 0x41, 0x18, 0x41, 0xff, 0xff,
    };
    const auto error = cbor::views::validate(bad, cbor::read_options(), checks);
    BOOST_TEST(!error);
    if (!error) {
        BOOST_TEST(error.error().code == cbor::make_error_code(cbor::errc::unexpected_eof));
        BOOST_TEST_EQ(*error.error().offset, 13U);
        BOOST_TEST_EQ(*error.error().item_offset, 12U);
        BOOST_TEST_EQ(error.error().path_size, 2U);
        BOOST_TEST(error.error().path[0].kind == cbor::path_kind::embedded_item);
        BOOST_TEST(error.error().path[1].kind == cbor::path_kind::embedded_item);
    }
    // When each nested root is a scalar byte string, the embedded depth still
    // counts.
    std::vector<std::uint8_t> input{0};
    for (unsigned level = 0; level < 64; ++level) {
        std::vector<std::uint8_t> outer{0xd8, 0x18};
        if (input.size() < 24) {
            outer.push_back(static_cast<std::uint8_t>(0x40U + input.size()));
        } else if (input.size() < 256) {
            outer.push_back(0x58);
            outer.push_back(static_cast<std::uint8_t>(input.size()));
        } else {
            outer.push_back(0x59);
            outer.push_back(static_cast<std::uint8_t>(input.size() >> 8U));
            outer.push_back(static_cast<std::uint8_t>(input.size()));
        }
        outer.insert(outer.end(), input.begin(), input.end());
        input = std::move(outer);
    }
    BOOST_TEST(cbor::views::validate(input, cbor::read_options(), checks).has_value());
    cbor::read_options limits;
    limits.max_depth = 63;
    auto const exhausted = cbor::views::validate(input, limits, checks);
    BOOST_TEST(!exhausted);
    if (!exhausted) {
        BOOST_TEST(exhausted.error().code == cbor::make_error_code(cbor::errc::depth_limit));
    }
}

// Given date text, calendar constraints and RFC4287 uppercase separators are
// mandatory.
void dates_and_budget() {
    // Scenario: dates and budget.
    // Given valid/invalid tagged dates and limited work budgets.
    // When validate semantics and duplicate comparisons.
    // Then date rules and examined-item budgets are enforced.

    cbor::validation_options checks;
    checks.known_tags = true;

    struct sample {
        std::string_view text;
        bool valid;
    };

    const auto samples = std::to_array<sample>({
        {.text = "2000-02-29T23:59:59Z", .valid = true},
        {.text = "1900-02-29T23:59:59Z", .valid = false},
        {.text = "2026-12-06T01:02:03.123456+03:30", .valid = true},
        {.text = "2026-12-06t01:02:03Z", .valid = false},
        {.text = "2026-12-06T01:02:03z", .valid = false},
        {.text = "2026-12-06T24:00:00Z", .valid = false},
        {.text = "2026-12-06T01:02:03.Z", .valid = false},
        {.text = "2026-12-06T01:02:03+24:00", .valid = false},
        {.text = "2026-12-06T01:02:03", .valid = false},
    });
    for (auto const& sample : samples) {
        std::vector<std::uint8_t> input{0xc0};
        if (sample.text.size() < 24) {
            input.push_back(static_cast<std::uint8_t>(0x60U + sample.text.size()));
        } else {
            input.push_back(0x78);
            input.push_back(static_cast<std::uint8_t>(sample.text.size()));
        }
        input.insert(input.end(), sample.text.begin(), sample.text.end());
        BOOST_TEST_EQ(cbor::views::validate(input, cbor::read_options(), checks).has_value(),
                      sample.valid);
    }
    checks.known_tags = false;
    checks.unique_keys = cbor::key_equivalence::encoded;
    const std::array<std::uint8_t, 7> map{0xa3, 0, 0, 1, 0, 2, 0};
    cbor::read_options limits;
    limits.max_items = 7;
    const auto bounded = cbor::views::validate(map, limits, checks);
    BOOST_TEST(!bounded);
    if (!bounded) {
        BOOST_TEST(bounded.error().code == cbor::make_error_code(cbor::errc::size_limit));
    }
}

// Fragment projections account for actual header reads, including argument-byte mapping.
void fragmented_mapping_has_linear_accounted_work() {
    // Given tag 24 containing an array in one-byte byte-string chunks.
    // When reading the projection sequentially and with a tight shared budget.
    // Then each new chunk costs one header and budget exhaustion interrupts mapping.
    constexpr std::size_t count = 64;
    std::vector<std::uint8_t> payload{0x98, static_cast<std::uint8_t>(count)};
    payload.resize(count + 2, 0);
    std::vector<std::uint8_t> wire{0xd8, 0x18, 0x5f};
    for (auto const byte : payload) {
        wire.push_back(0x41);
        wire.push_back(byte);
    }
    wire.push_back(0xff);
    cbor::validation_options semantics;
    semantics.known_tags = true;
    BOOST_TEST(cbor::views::validate(wire, cbor::read_options(), semantics).has_value());

    cbor::read_options const options;
    cbor::detail::traversal_state work;
    const auto header =
        cbor::detail::read_header<cbor::default_traits>(cbor::bytes_view(wire), 0, options, work);
    if (!BOOST_TEST(header.has_value())) {
        return;
    }
    cbor::detail::fragment_reader<cbor::default_traits> reader(wire);
    if (!BOOST_TEST(reader.push(*header, options, work).has_value())) {
        return;
    }
    const auto before = work.examined;
    for (std::size_t index = 0; index < payload.size(); ++index) {
        BOOST_TEST_EQ(reader[index], payload[index]);
    }
    BOOST_TEST_EQ(work.examined - before, payload.size());

    cbor::detail::traversal_state limited_work;
    cbor::read_options limited;
    limited.max_items = payload.size() + 4;
    const auto outer = cbor::detail::read_header<cbor::default_traits>(cbor::bytes_view(wire), 0,
                                                                       limited, limited_work);
    if (!BOOST_TEST(outer.has_value())) {
        return;
    }
    cbor::detail::fragment_reader<cbor::default_traits> limited_reader(wire);
    if (!BOOST_TEST(limited_reader.push(*outer, limited, limited_work).has_value())) {
        return;
    }
    const auto inner = cbor::detail::read_wire_header<cbor::default_traits>(limited_reader, 0,
                                                                            limited, limited_work);
    if (BOOST_TEST(inner.has_error())) {
        BOOST_TEST(inner.error().code == cbor::make_error_code(cbor::errc::size_limit));
        BOOST_TEST(inner.error().offset == 5U);
        BOOST_TEST_EQ(limited_work.examined, limited.max_items);
    }
}

// Shared limits stop nested projections at physical locations without hidden rescans.
void nested_fragment_mapping_preserves_bounded_work() {
    // Given two fragmented tag-24 layers around a bounded array.
    // When traversing payloads and tightening the public examined-item budget.
    // Then sequential mapping is linear and failures remain resource diagnostics.
    const auto wrap = [](cbor::bytes_view payload) {
        std::vector<std::uint8_t> wire{0xd8, 0x18, 0x5f};
        for (auto const byte : payload) {
            wire.push_back(0x41);
            wire.push_back(byte);
        }
        wire.push_back(0xff);
        return wire;
    };
    std::vector<std::uint8_t> payload{0x98, 64};
    payload.resize(66, 0);
    const auto inner_wire = wrap(payload);
    const auto wire = wrap(inner_wire);
    cbor::validation_options validation;
    validation.known_tags = true;
    BOOST_TEST(cbor::views::validate(wire, cbor::read_options(), validation).has_value());

    cbor::read_options const options;
    cbor::detail::traversal_state work;
    const auto outer =
        cbor::detail::read_header<cbor::default_traits>(cbor::bytes_view(wire), 0, options, work);
    if (!BOOST_TEST(outer.has_value())) {
        return;
    }
    cbor::detail::fragment_reader<cbor::default_traits> reader(wire);
    if (!BOOST_TEST(reader.push(*outer, options, work).has_value())) {
        return;
    }
    const auto inner = cbor::detail::read_header<cbor::default_traits>(reader, 0, options, work);
    if (!BOOST_TEST(inner.has_value())) {
        return;
    }
    if (!BOOST_TEST(reader.push(*inner, options, work).has_value())) {
        return;
    }
    const auto before = work.examined;
    for (std::size_t index = 0; index < payload.size(); ++index) {
        BOOST_TEST_EQ(reader[index], payload[index]);
    }
    BOOST_TEST(work.examined - before >= payload.size());
    BOOST_TEST(work.examined - before <= (4 * payload.size()) + 8);

    std::size_t completed = 0;
    for (std::size_t budget = 0; budget <= 4096; budget += 17) {
        cbor::read_options limited;
        limited.max_items = budget;
        const auto result = cbor::views::validate(wire, limited, validation);
        if (result) {
            ++completed;
            continue;
        }
        BOOST_TEST(result.error().code == cbor::make_error_code(cbor::errc::size_limit));
        BOOST_TEST(result.error().stage == cbor::error_stage::resource);
        if (BOOST_TEST(result.error().offset.has_value())) {
            BOOST_TEST(*result.error().offset <= wire.size());
        }
        if (BOOST_TEST(result.error().item_offset.has_value())) {
            BOOST_TEST(*result.error().item_offset <= wire.size());
        }
    }
    BOOST_TEST(completed != 0);
}

}  // namespace

int main() {
    nested_fragment_mapping_preserves_bounded_work();
    fragmented_mapping_has_linear_accounted_work();
    nested_fragments();
    dates_and_budget();
    known_tags();
    duplicate_keys();
    embedded();
    components();
    return boost::report_errors();
}
