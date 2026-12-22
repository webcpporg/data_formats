// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <array>
#include <cstdlib>
#include <optional>
#include <webcpp/data_formats/cbor/adapters/boost_json.hpp>
#include <webcpp/data_formats/cbor/adapters/context.hpp>
#include <webcpp/data_formats/cbor/adapters/diagnostics.hpp>
#include <webcpp/data_formats/cbor/adapters/document.hpp>
#include <webcpp/data_formats/cbor/config.hpp>

namespace {
namespace cbor = webcpp::data_formats::cbor;
namespace codecs = webcpp::codecs;
namespace doc = webcpp::document;

/** Successful materialization and encoding converge to a stable wire representation. */
template <class Value, class Format>
void check_dom(Format const& format, cbor::bytes_view input) {
    std::optional<cbor::diagnostic> error;
    const auto observed = cbor::adapters::with_diagnostics(format, error);
    const auto value = codecs::decode<Value>(observed, input);
    if (!value) {
        if (error && (error->offset.value_or(0) > input.size() ||
                      error->item_offset.value_or(0) > input.size())) {
            std::abort();
        }
        return;
    }
    if (error) {
        std::abort();
    }
    const auto wire = codecs::encode(observed, *value);
    if (!wire) {
        return;
    }
    if (error || !cbor::views::validate(*wire)) {
        std::abort();
    }
    const auto restored = codecs::decode<Value>(observed, *wire);
    if (!restored || error) {
        std::abort();
    }
    const auto stable = codecs::encode(observed, *restored);
    if (!stable || error || *wire != *stable) {
        std::abort();
    }
}

/** Exercises both exact decimal and JavaScript numeric mappings with explicit scratch. */
template <class Traits>
void check_document(cbor::format const& base, cbor::bytes_view input) {
    std::array<std::uint8_t, 2048> strings{};
    std::array<std::uint8_t, 4096> numbers{};
    std::array<cbor::adapters::document_order_entry<Traits, doc::owned>, 256> order{};
    cbor::adapters::document_context<Traits> context;
    context.max_bytes = 131072;
    context.string_workspace = strings;
    context.number_workspace = numbers;
    context.map_order = order;
    for (auto const dates : {
             cbor::adapters::date_mapping::disabled,
             cbor::adapters::date_mapping::utc_rfc3339,
             cbor::adapters::date_mapping::epoch_seconds_exact,
         }) {
        context.dates = dates;
        check_dom<doc::basic_document<Traits>>(cbor::adapters::with_context(base, context), input);
    }
    context.numbers = cbor::adapters::document_number_mapping::decimal_fraction;
    check_dom<doc::basic_document<Traits>>(cbor::adapters::with_context(base, context), input);
}

/** Bounds input and storage while reaching JSON, document and their encoding bridges. */
void check_bridges(cbor::bytes_view input) {
    if (input.size() > 1024) {
        return;
    }
    std::array<std::uint8_t, 4096> keys{};
    std::array<std::size_t, 512> order{};
    cbor::format base;
    base.reading.max_input_bytes = 8192;
    base.reading.max_string_bytes = 8192;
    base.reading.max_items = 8192;
    base.encoding.max_output_bytes = 8192;
    base.encoding.max_string_bytes = 8192;
    base.workspace.key_bytes = keys;
    if (!input.empty()) {
        base.encoding.profile = static_cast<cbor::encoding_profile>(input.back() % 3U);
    }
    cbor::adapters::boost_json_context context;
    context.map_order = order;
    check_dom<boost::json::value>(cbor::adapters::with_context(base, context), input);
    check_document<doc::default_traits>(base, input);
    check_document<doc::js_traits>(base, input);
}
}  // namespace

/** LibFuzzer entry for strict JSON/document decode and direct encoding bridges. */
// LibFuzzer requires this ABI spelling.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    check_bridges({data, size});
    return 0;
}
