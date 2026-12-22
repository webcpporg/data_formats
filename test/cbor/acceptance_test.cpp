// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <algorithm>
#include <array>
#include <boost/core/lightweight_test.hpp>
#include <functional>
#include <string>
#include <vector>
#include <webcpp/data_formats/cbor/adapters/handler.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/cursor.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>
#include <webcpp/data_formats/cbor/validate.hpp>
#include "corpus_data.hpp"
#include "parser_probe.hpp"
#include "test_trace.hpp"

namespace {
namespace cbor = webcpp::data_formats::cbor;

/** A complete fixture's proper prefixes must all remain incomplete. */
void prefixes(cbor::bytes_view bytes) {
    for (std::size_t prefix = 0; prefix < bytes.size(); ++prefix) {
        BOOST_TEST(!cbor::views::validate(bytes.first(prefix)));
    }
}

/** Pull events and incremental events both match an independently authored fixture. */
void accepted_fixture(corpus::fixture const& fixture, cbor::bytes_view bytes) {
    corpus::trace pull;
    cbor::bytes_cursor cursor(bytes);
    for (;;) {
        const auto event = cursor.next();
        BOOST_TEST(event.has_value());
        if (!event || !*event) {
            break;
        }
        pull(**event);
    }
    BOOST_TEST_EQ(pull.value, fixture.trace);
    if (pull.value != fixture.trace) {
        std::cerr << "Trace mismatch: " << fixture.id << "\n";
    }
    prefixes(bytes);
}

/** Rejections preserve the independently classified native error and physical offset. */
void rejected_fixture(corpus::fixture const& fixture, cbor::result<void> const& validated) {
    if (validated) {
        std::cerr << "Unexpected acceptance: " << fixture.id << "\n";
        return;
    }
    if (fixture.error == 0) {
        return;
    }
    if (validated.error().code.value() != fixture.error ||
        validated.error().offset != fixture.offset) {
        std::cerr << "Diagnostic mismatch: " << fixture.id << " actual "
                  << validated.error().code.value() << ":" << validated.error().offset.value_or(0)
                  << " expected " << fixture.error << ":" << fixture.offset.value_or(0) << "\n";
    }
    BOOST_TEST_EQ(validated.error().code.value(), fixture.error);
    BOOST_TEST(validated.error().offset == fixture.offset);
}

// Independent EDN expectations agree with validation, pull events and every input split.
void imported_cases() {
    // Scenario: imported cases.
    // Given pinned fixtures with independent semantic/error expectations.
    // When validating each case, every proper prefix and every transport split.
    // Then wire results, offsets and traces match the independent expectations.
    std::size_t accepted = 0;
    std::size_t rejected = 0;
    for (auto const& fixture : corpus::cases) {
        const auto bytes = corpus::unhex(fixture.hex);
        corpus::check_partitions(bytes, fixture.id);
        cbor::validation_options options;
        options.known_tags = fixture.semantic;
        const auto validated = cbor::views::validate(bytes, cbor::read_options(), options);
        BOOST_TEST_EQ(validated.has_value(), fixture.accepted);
        if (!fixture.accepted) {
            ++rejected;
            rejected_fixture(fixture, validated);
            continue;
        }
        ++accepted;
        if (!validated) {
            std::cerr << "Unexpected rejection: " << fixture.id << "\n";
            continue;
        }
        accepted_fixture(fixture, bytes);
    }
    BOOST_TEST(accepted >= 80U);
    BOOST_TEST(rejected >= 120U);
}

}  // namespace

int main() {
    imported_cases();
    return boost::report_errors();
}
