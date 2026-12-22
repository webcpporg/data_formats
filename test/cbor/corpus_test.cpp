// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <algorithm>
#include <boost/core/lightweight_test.hpp>
#include <optional>
#include <vector>
#include <webcpp/data_formats/cbor/adapters/boost_json.hpp>
#include <webcpp/data_formats/cbor/adapters/document.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/view.hpp>
#include "corpus_data.hpp"
#include "test_trace.hpp"

namespace {
namespace cbor = webcpp::data_formats::cbor;

/** Stores pending test traversal work outside the constrained WebAssembly call stack. */
struct view_step {
    std::optional<cbor::views::item_view> item;
    char close = 0;
};

/** Reads independent scalar fields from one lazy descriptor. */
bool view_scalar(cbor::views::item_view const& item, corpus::trace& out) {
    switch (item.type()) {
        case cbor::kind::unsigned_integer:
        case cbor::kind::negative_integer: {
            auto value = item.as_integer();
            if (!BOOST_TEST(value.has_value())) {
                return false;
            }
            out.value += (value->negative ? "n:" : "u:") + std::to_string(value->argument) + ";";
            return true;
        }
        case cbor::kind::floating_point: {
            auto value = item.as_float_bits();
            if (!BOOST_TEST(value.has_value())) {
                return false;
            }
            out(cbor::event_view(cbor::event_kind::floating_point, cbor::event_location(), *value));
            return true;
        }
        case cbor::kind::boolean: {
            auto value = item.as_bool();
            if (!BOOST_TEST(value.has_value())) {
                return false;
            }
            out.value += *value ? "true;" : "false;";
            return true;
        }
        case cbor::kind::null: out.value += "null;"; return true;
        case cbor::kind::undefined: out.value += "undefined;"; return true;
        case cbor::kind::simple: {
            auto value = item.as_simple();
            if (!BOOST_TEST(value.has_value())) {
                return false;
            }
            out.value += "simple:" + std::to_string(*value) + ";";
            return true;
        }
        default: return false;
    }
}

/** Visits one text string through its public descriptor API. */
bool view_text_string(cbor::views::item_view const& item, corpus::trace& out) {
    auto text = item.as_text();
    if (!BOOST_TEST(text.has_value())) {
        return false;
    }
    out.value += "s:";
    for (auto chunk : text->chunks()) {
        if (!BOOST_TEST(chunk.has_value())) {
            return false;
        }
        out.hex({reinterpret_cast<std::uint8_t const*>(chunk->data()), chunk->size()});
    }
    out.value += ';';
    return true;
}

/** Visits one byte string through its public descriptor API. */
bool view_byte_string(cbor::views::item_view const& item, corpus::trace& out) {
    auto bytes = item.as_bytes();
    if (!BOOST_TEST(bytes.has_value())) {
        return false;
    }
    out.value += "b:";
    for (auto chunk : bytes->chunks()) {
        if (!BOOST_TEST(chunk.has_value())) {
            return false;
        }
        out.hex(*chunk);
    }
    out.value += ';';
    return true;
}

/** Visits one array through its public descriptor API. */
bool view_array(cbor::views::item_view const& item, corpus::trace& out,
                std::vector<view_step>& pending) {
    auto array = item.as_array();
    if (!BOOST_TEST(array.has_value())) {
        return false;
    }
    out.value += "a[";
    pending.push_back({.item = {}, .close = ']'});
    const auto first = pending.size();
    for (auto child : *array) {
        if (!BOOST_TEST(child.has_value())) {
            return false;
        }
        pending.push_back({.item = *child});
    }
    std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(first), pending.end());
    return true;
}

/** Visits one map through its public descriptor API. */
bool view_map(cbor::views::item_view const& item, corpus::trace& out,
              std::vector<view_step>& pending) {
    auto map = item.as_map();
    if (!BOOST_TEST(map.has_value())) {
        return false;
    }
    out.value += "m{";
    pending.push_back({.item = {}, .close = '}'});
    const auto first = pending.size();
    for (auto entry : *map) {
        if (!BOOST_TEST(entry.has_value())) {
            return false;
        }
        pending.push_back({.item = entry->key});
        pending.push_back({.item = entry->value});
    }
    std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(first), pending.end());
    return true;
}

/** Visits one lazy descriptor without using the event parser or a recursive call. */
bool view_trace_node(cbor::views::item_view const& item, corpus::trace& out,
                     std::vector<view_step>& pending) {
    for (auto const tag : item.tags()) {
        out.value += "tag:" + std::to_string(tag) + ";";
    }
    switch (item.type()) {
        case cbor::kind::text_string: return view_text_string(item, out);
        case cbor::kind::byte_string: return view_byte_string(item, out);
        case cbor::kind::array: return view_array(item, out, pending);
        case cbor::kind::map: return view_map(item, out, pending);
        default: return view_scalar(item, out);
    }
}

/** Walks descriptors iteratively with test-owned dynamic storage. */
bool view_trace(cbor::views::item_view const& item, corpus::trace& out) {
    std::vector<view_step> pending{{.item = item}};
    while (!pending.empty()) {
        auto next = pending.back();
        pending.pop_back();
        if (next.item) {
            if (!view_trace_node(*next.item, out, pending)) {
                return false;
            }
        } else {
            out.value += next.close;
        }
    }
    return true;
}

/** Formats a borrowed key independently of any CBOR writer. */
void trace_key(std::string_view key, corpus::trace& out) {
    out.value += "s:";
    out.hex({reinterpret_cast<std::uint8_t const*>(key.data()), key.size()});
    out.value += ';';
}

/** Formats a common-domain JSON scalar through its public accessors. */
void json_scalar(boost::json::value const& value, corpus::trace& out) {
    if (value.is_null()) {
        out.value += "null;";
    } else if (value.is_bool()) {
        out.value += value.as_bool() ? "true;" : "false;";
    } else if (value.is_uint64()) {
        out.value += "u:" + std::to_string(value.as_uint64()) + ";";
    } else if (value.is_int64()) {
        const auto number = value.as_int64();
        out.value += number < 0
                         ? "n:" + std::to_string(static_cast<std::uint64_t>(-(number + 1))) + ";"
                         : "u:" + std::to_string(number) + ";";
    } else if (value.is_string()) {
        auto const& text = value.as_string();
        trace_key(std::string_view(text.data(), text.size()), out);
    } else {
        BOOST_ERROR("Unexpected common-domain JSON value");
    }
}

/** One test-owned pending JSON node, with an optional preceding object key. */
struct json_step {
    boost::json::value const* value{};
    std::string_view key{};
    bool has_key{};
    char close{};
};

/** Queues children in reverse visitation order without recursive calls. */
void json_trace_node(boost::json::value const& value, corpus::trace& out,
                     std::vector<json_step>& pending) {
    if (value.is_array()) {
        out.value += "a[";
        pending.push_back({.close = ']'});
        const auto first = pending.size();
        for (auto const& child : value.as_array()) {
            pending.push_back({.value = &child});
        }
        std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(first), pending.end());
    } else if (value.is_object()) {
        out.value += "m{";
        pending.push_back({.close = '}'});
        const auto first = pending.size();
        for (auto const& entry : value.as_object()) {
            const auto key = entry.key();
            pending.push_back({
                .value = &entry.value(),
                .key = std::string_view(key.data(), key.size()),
                .has_key = true,
            });
        }
        std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(first), pending.end());
    } else {
        json_scalar(value, out);
    }
}

/** Visits common-domain JSON fields without serializing them through the CBOR writer. */
void json_trace(boost::json::value const& value, corpus::trace& out) {
    std::vector<json_step> pending{{.value = &value}};
    while (!pending.empty()) {
        const auto next = pending.back();
        pending.pop_back();
        if (next.value == nullptr) {
            out.value += next.close;
            continue;
        }
        if (next.has_key) {
            trace_key(next.key, out);
        }
        json_trace_node(*next.value, out, pending);
    }
}

/** The immutable default document handle inspected by the independent DOM oracle. */
using document_handle =
    webcpp::document::basic_const_value<webcpp::document::default_traits, webcpp::document::owned>;

/** Formats one exact common-domain document scalar through public accessors. */
bool document_scalar(document_handle const& value, corpus::trace& out) {
    namespace doc = webcpp::document;
    switch (value.kind()) {
        case doc::kind::null: out.value += "null;"; return true;
        case doc::kind::boolean: {
            const auto boolean = value.get<bool>();
            if (!BOOST_TEST(boolean.has_value())) {
                return false;
            }
            out.value += *boolean ? "true;" : "false;";
            return true;
        }
        case doc::kind::number: {
            const auto number = value.get<std::int64_t>();
            if (number) {
                out.value +=
                    *number < 0
                        ? "n:" + std::to_string(static_cast<std::uint64_t>(-(*number + 1))) + ";"
                        : "u:" + std::to_string(*number) + ";";
            } else {
                const auto argument = value.get<std::uint64_t>();
                if (!BOOST_TEST(argument.has_value())) {
                    return false;
                }
                out.value += "u:" + std::to_string(*argument) + ";";
            }
            return true;
        }
        case doc::kind::string: {
            const auto text = value.get<std::string_view>();
            if (!BOOST_TEST(text.has_value())) {
                return false;
            }
            trace_key(*text, out);
            return true;
        }
        default: BOOST_ERROR("Unexpected common-domain document value"); return false;
    }
}

/** One immutable pending document node, optionally preceded by its object's key. */
struct document_step {
    std::optional<document_handle> value{};
    std::string_view key{};
    bool has_key{};
    char close{};
};

/** Enqueues one container without using the implementation's traversal machinery. */
bool document_trace_node(document_handle const& value, corpus::trace& out,
                         std::vector<document_step>& pending) {
    namespace doc = webcpp::document;
    if (value.kind() == doc::kind::array) {
        out.value += "a[";
        pending.push_back({.close = ']'});
        const auto first = pending.size();
        for (auto const child : value) {
            pending.push_back({.value = child});
        }
        std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(first), pending.end());
    } else if (value.kind() == doc::kind::object) {
        out.value += "m{";
        pending.push_back({.close = '}'});
        const auto first = pending.size();
        for (auto const entry : value.entries()) {
            pending.push_back({.value = entry.second, .key = entry.first, .has_key = true});
        }
        std::reverse(pending.begin() + static_cast<std::ptrdiff_t>(first), pending.end());
    } else {
        return document_scalar(value, out);
    }
    return true;
}

/** Visits document fields with test-owned traversal storage and no CBOR re-encoding. */
bool document_trace(document_handle const& value, corpus::trace& out) {
    std::vector<document_step> pending{{.value = value}};
    while (!pending.empty()) {
        const auto next = pending.back();
        pending.pop_back();
        if (!next.value) {
            out.value += next.close;
            continue;
        }
        if (next.has_key) {
            trace_key(next.key, out);
        }
        if (!document_trace_node(*next.value, out, pending)) {
            return false;
        }
    }
    return true;
}

}  // namespace

int main() {
    // Scenario: all public traversal and DOM paths agree with independent typed fixtures.
    // Given upstream EDN expectations and immutable CBOR bytes.
    // When views and each compatible DOM are inspected through their own public accessors.
    // Then their semantic fields match the independent expectation without CBOR re-encoding.

    std::size_t compared = 0;
    for (auto const& fixture : corpus::cases) {
        if (!fixture.accepted) {
            continue;
        }
        const auto input = corpus::unhex(fixture.hex);
        auto lazy = cbor::views::read(input);
        if (!BOOST_TEST(lazy.has_value())) {
            continue;
        }
        corpus::trace walked;
        if (view_trace(lazy->root(), walked)) {
            BOOST_TEST_EQ(walked.value, fixture.trace);
        }
        if (!fixture.common) {
            continue;
        }
        auto json = webcpp::codecs::decode<boost::json::value>(cbor::format(), input);
        if (!BOOST_TEST(json.has_value())) {
            continue;
        }
        corpus::trace json_result;
        json_trace(*json, json_result);
        BOOST_TEST_EQ(json_result.value, fixture.trace);
        std::array<std::uint8_t, 4096> scratch{};
        cbor::adapters::document_context<> context;
        context.string_workspace = scratch;
        auto document = webcpp::codecs::decode<webcpp::document::basic_document<>>(
            cbor::adapters::with_context(cbor::format(), context), input);
        if (!BOOST_TEST(document.has_value())) {
            continue;
        }
        corpus::trace document_result;
        if (document_trace(document->root(), document_result)) {
            BOOST_TEST_EQ(document_result.value, fixture.trace);
        }
        ++compared;
    }
    BOOST_TEST(compared >= 30U);
    return boost::report_errors();
}
