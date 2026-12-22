// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/diagnostic.hpp>
#include <webcpp/data_formats/cbor/options.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <string_view>
#include <type_traits>

namespace cbor = webcpp::data_formats::cbor;

namespace {

void diagnostics_own_locations_and_format_without_partial_output() {
    // Scenario: diagnostics own locations and format without partial output.
    // Given an owned diagnostic and bounded output buffers.
    // When copy the diagnostic and format into adequate and short storage.
    // Then locations survive copying and a short buffer stays unchanged.

    // Scenario: a saved error owns its location after its producer disappears.
    // Given a diagnostic with an array path and no reference to the input.
    cbor::diagnostic saved{};
    {
        cbor::diagnostic local{};
        local.code = cbor::make_error_code(cbor::errc::unexpected_eof);
        local.stage = cbor::error_stage::syntax;
        local.offset = 4;
        local.item_offset = 3;
        local.path[0] = {.kind = cbor::path_kind::array_element, .index = 2};
        local.path_size = 1;
        saved = local;
    }
    // When the saved diagnostic is consumed and formatted.
    cbor::result<int> const value = saved;
    if (!BOOST_TEST(value.has_error())) {
        return;
    }
    BOOST_TEST(value.error().code == cbor::errc::unexpected_eof);
    BOOST_TEST_EQ(*value.error().offset, 4U);
    std::array<char, 160> output{};
    const auto formatted = cbor::format_diagnostic(saved, output);
    if (!BOOST_TEST(formatted.has_value())) {
        return;
    }
    const std::string_view message(output.data(), *formatted);
    // Then its own error and physical locations remain available.
    BOOST_TEST(message.contains("unexpected_eof"));
    BOOST_TEST(message.contains("offset=4"));
    BOOST_TEST(message.contains("item=3"));
    BOOST_TEST(message.contains("[2]"));

    // And insufficient formatting storage is left unchanged.
    std::array<char, 2> small{'x', 'y'};
    const auto insufficient = cbor::format_diagnostic(saved, small);
    if (BOOST_TEST(insufficient.has_error())) {
        BOOST_TEST(insufficient.error().code == cbor::errc::output_too_small);
    }
    BOOST_TEST_EQ(small[0], 'x');
    BOOST_TEST_EQ(small[1], 'y');
}

struct wide_traits : cbor::default_traits {
    static constexpr std::size_t diagnostic_path_capacity = 32;
};

void custom_traits_preserve_the_error_type() {
    // Scenario: custom traits preserve the error type.
    // Given a traits policy with nondefault diagnostic capacity.
    // When construct a failed result and validate configured limits.
    // Then the native result retains the selected policy and rejects excess capacity.

    // Scenario: a custom diagnostic retains a path longer than the default.
    cbor::basic_diagnostic<wide_traits> diagnostic{};
    diagnostic.code = cbor::make_error_code(cbor::errc::depth_limit);
    diagnostic.path_size = 24;
    for (std::size_t i = 0; i < diagnostic.path_size; ++i) {
        diagnostic.path[i] = {.kind = cbor::path_kind::array_element, .index = i};
    }
    cbor::basic_result<void, wide_traits> const result = diagnostic;
    if (!BOOST_TEST(result.has_error())) {
        return;
    }
    BOOST_TEST_EQ(result.error().path_size, 24U);
    BOOST_TEST_EQ(result.error().path[23].index, 23U);
    std::array<char, 256> output{};
    const auto formatted = cbor::format_diagnostic(result.error(), output);
    if (BOOST_TEST(formatted.has_value())) {
        BOOST_TEST(std::string_view(output.data(), *formatted).ends_with("[23]"));
    }
}

void external_errors_keep_the_original_category() {
    // Scenario: external errors keep the original category.
    // Given an error code from a foreign category.
    // When carry it in a native diagnostic.
    // Then the original category and value remain intact.

    // Scenario: a sink error is preserved rather than replaced by a CBOR code.
    cbor::diagnostic diagnostic{};
    diagnostic.code = boost::system::errc::make_error_code(boost::system::errc::no_space_on_device);
    diagnostic.stage = cbor::error_stage::output;
    cbor::result<void> const result = diagnostic;
    if (BOOST_TEST(result.has_error())) {
        BOOST_TEST(result.error().code == boost::system::errc::no_space_on_device);
        BOOST_TEST(result.error().code.category() != cbor::error_category());
    }
}

}  // namespace

int main() {
    diagnostics_own_locations_and_format_without_partial_output();
    custom_traits_preserve_the_error_type();
    external_errors_keep_the_original_category();
    return boost::report_errors();
}
