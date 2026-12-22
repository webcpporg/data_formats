// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#ifndef WEBCPP_DATA_FORMATS_CBOR_TEST_PARSER_PROBE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_TEST_PARSER_PROBE_HPP

#include <algorithm>
#include <array>
#include <boost/core/lightweight_test.hpp>
#include <functional>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <webcpp/data_formats/cbor/adapters/handler.hpp>
#include <webcpp/data_formats/cbor/parser.hpp>
#include "test_trace.hpp"

namespace corpus {
/** A transport-independent semantic prefix and the parser's final result. */
struct parser_observation {
    std::string events;
    std::optional<webcpp::data_formats::cbor::diagnostic> error;
    std::size_t consumed{};
};

/** Records semantic events while allowing uncompleted transport parts to differ. */
struct partition_trace {
    trace events;
    std::optional<std::size_t> pending_payload;

    webcpp::data_formats::cbor::result<webcpp::data_formats::cbor::event_action> operator()(
        webcpp::data_formats::cbor::event_view const& event) {
        namespace cbor = webcpp::data_formats::cbor;
        const auto action = events(event);
        if (event.type() == cbor::event_kind::begin_text ||
            event.type() == cbor::event_kind::begin_bytes) {
            pending_payload = events.value.size();
        } else if (event.type() == cbor::event_kind::end_text ||
                   event.type() == cbor::event_kind::end_bytes) {
            pending_payload.reset();
        }
        return action;
    }

    void discard_unfinished_parts() {
        if (pending_payload) {
            events.value.resize(*pending_payload);
        }
    }
};

/** Feeds a partition plan, stopping at the parser's first root or first error. */
inline parser_observation observe_parser(webcpp::data_formats::cbor::bytes_view input,
                                         std::span<std::size_t const> pieces) {
    namespace cbor = webcpp::data_formats::cbor;
    partition_trace recorded;
    cbor::basic_parser parser(cbor::adapters::event_handler(std::ref(recorded)));
    parser_observation observed;
    for (auto const requested : pieces) {
        const auto length = std::min(requested, input.size() - observed.consumed);
        const auto progress = parser.write_some(input.subspan(observed.consumed, length));
        if (!progress) {
            observed.error.emplace(progress.error());
            break;
        }
        observed.consumed += progress->consumed;
        if (progress->status == cbor::parse_status::item_complete) {
            break;
        }
        BOOST_TEST_EQ(progress->consumed, length);
    }
    if (!observed.error) {
        const auto finished = parser.finish();
        if (!finished) {
            observed.error.emplace(finished.error());
        }
    }
    recorded.discard_unfinished_parts();
    observed.events = std::move(recorded.events.value);
    return observed;
}

/** Compares owned diagnostics, including all recorded physical and positional fields. */
inline bool same_diagnostic(std::optional<webcpp::data_formats::cbor::diagnostic> const& left,
                            std::optional<webcpp::data_formats::cbor::diagnostic> const& right) {
    if (left.has_value() != right.has_value()) {
        return false;
    }
    if (!left) {
        return true;
    }
    if (left->code != right->code || left->stage != right->stage || left->offset != right->offset ||
        left->item_offset != right->item_offset || left->path_size != right->path_size ||
        left->path_truncated != right->path_truncated) {
        return false;
    }
    for (std::size_t index = 0; index < left->path_size; ++index) {
        if (left->path[index].kind != right->path[index].kind ||
            left->path[index].index != right->path[index].index) {
            return false;
        }
    }
    return true;
}

/** One partition must preserve the semantic prefix and exact failure independently of framing. */
inline void check_partition(webcpp::data_formats::cbor::bytes_view input,
                            std::span<std::size_t const> pieces, parser_observation const& expected,
                            std::string_view identifier) {
    const auto actual = observe_parser(input, pieces);
    const bool equal = actual.events == expected.events &&
                       same_diagnostic(actual.error, expected.error) &&
                       (actual.error || actual.consumed == expected.consumed);
    if (!equal) {
        std::cerr << "Parser partition mismatch: " << identifier << "\n";
        BOOST_TEST_EQ(actual.events, expected.events);
        BOOST_TEST(same_diagnostic(actual.error, expected.error));
        if (!actual.error && !expected.error) {
            BOOST_TEST_EQ(actual.consumed, expected.consumed);
        }
    }
}

/** Constructs a deterministic multipart plan that spans headers, arguments and payloads. */
inline std::vector<std::size_t> partition_plan(std::size_t size,
                                               std::span<std::size_t const> pattern) {
    std::vector<std::size_t> pieces;
    std::size_t position = 0;
    while (position < size) {
        const auto length = std::min(pattern[pieces.size() % pattern.size()], size - position);
        pieces.push_back(length);
        position += length;
    }
    if (pieces.empty()) {
        pieces.push_back(0);
    }
    return pieces;
}

/** Applies A14 to every fixture, including syntax, semantic and external-framing rejections. */
inline void check_partitions(webcpp::data_formats::cbor::bytes_view input,
                             std::string_view identifier) {
    const std::array single{input.size()};
    const auto baseline = observe_parser(input, single);
    for (std::size_t split = 0; split <= input.size(); ++split) {
        const std::array pieces{split, input.size() - split};
        check_partition(input, pieces, baseline, identifier);
    }
    const std::array<std::size_t, 1> bytewise{1};
    check_partition(input, partition_plan(input.size(), bytewise), baseline, identifier);
    constexpr std::array<std::size_t, 4> first{1, 3, 2, 7};
    constexpr std::array<std::size_t, 4> second{5, 1, 8, 2};
    check_partition(input, partition_plan(input.size(), first), baseline, identifier);
    check_partition(input, partition_plan(input.size(), second), baseline, identifier);
}
}  // namespace corpus
#endif  // WEBCPP_DATA_FORMATS_CBOR_TEST_PARSER_PROBE_HPP
