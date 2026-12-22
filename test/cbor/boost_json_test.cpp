// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <cmath>
#include <vector>
#include <webcpp/data_formats/cbor/adapters/boost_json.hpp>
#include <webcpp/data_formats/cbor/adapters/diagnostics.hpp>

namespace {
namespace cbor = webcpp::data_formats::cbor;
namespace codecs = webcpp::codecs;
namespace json = boost::json;

// Given a supported JSON tree, direct CBOR mapping preserves its structured
// values.
void structured_values() {
    // Scenario: structured values.
    // Given nested JSON-compatible literal CBOR.
    // When decode and encode structured values.
    // Then fields and literal encoded bytes agree without a text intermediary.

    json::object input;
    input.emplace("n", 42);
    input.emplace("a", json::array{true, nullptr});
    input.emplace("s", "hi");
    const std::vector<std::uint8_t> expected{
        0xa3, 0x61, 'n', 0x18, 0x2a, 0x61, 'a', 0x82, 0xf5, 0xf6, 0x61, 's', 0x62, 'h', 'i',
    };
    auto encoded = codecs::encode(cbor::format(), input);
    BOOST_TEST(encoded.has_value());
    if (!encoded) {
        return;
    }
    BOOST_TEST(*encoded == expected);
    auto decoded = codecs::decode<json::object>(cbor::format(), expected);
    BOOST_TEST(decoded.has_value());
    if (!decoded) {
        return;
    }
    BOOST_TEST_EQ(decoded->at("n").as_uint64(), 42U);
    BOOST_TEST(decoded->at("a").as_array()[0].as_bool());
    BOOST_TEST(decoded->at("a").as_array()[1].is_null());
    BOOST_TEST(decoded->at("s").as_string() == "hi");
    const std::array<std::uint8_t, 1> empty_map{0xa0};
    const std::array<std::uint8_t, 1> empty_array{0x80};
    const std::array<std::uint8_t, 1> scalar{0};
    BOOST_TEST(codecs::decode<json::object>(cbor::format(), empty_map).has_value());
    BOOST_TEST(codecs::decode<json::array>(cbor::format(), empty_array).has_value());
    BOOST_TEST(!codecs::decode<json::object>(cbor::format(), scalar));
}

// Given unsupported CBOR structure, strict mapping never invents JSON strings
// or key coercions.
void strict_mapping() {
    // Scenario: strict mapping.
    // Given unsupported CBOR kinds, duplicate keys and wrong root kinds.
    // When request strict JSON values, objects and arrays.
    // Then unsupported representations fail without coercion.

    const std::vector<std::vector<std::uint8_t>> unsupported{
        {0xa1, 1, 0}, {0x41, 0}, {0xf7}, {0xf0}, {0xc0, 0}, {0xd8, 0x64, 0},
    };
    for (auto const& input : unsupported) {
        auto const decoded = codecs::decode<json::value>(cbor::format(), input);
        BOOST_TEST(!decoded);
        if (!decoded) {
            BOOST_TEST(decoded.error() ==
                       cbor::make_error_code(cbor::errc::unsupported_representation));
        }
    }
    const std::vector<std::uint8_t> duplicate{0xa2, 0x61, 'a', 0, 0x7f, 0x61, 'a', 0xff, 1};
    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    auto const decoded = codecs::decode<json::value>(format, duplicate);
    BOOST_TEST(!decoded);
    if (!decoded) {
        BOOST_TEST(decoded.error() == cbor::make_error_code(cbor::errc::duplicate_key));
    }
    BOOST_TEST(collector.has_value());
    if (collector) {
        BOOST_TEST_EQ(collector->path_size, 1U);
        BOOST_TEST(collector->path[0].kind == cbor::path_kind::map_key);
        BOOST_TEST_EQ(collector->path[0].index, 1U);
    }
    const auto too_negative = std::to_array<std::uint8_t>({
        0x3b,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
        0xff,
    });
    auto const overflow = codecs::decode<json::value>(format, too_negative);
    BOOST_TEST(!overflow);
    if (!overflow) {
        BOOST_TEST(overflow.error() == cbor::make_error_code(cbor::errc::number_out_of_range));
    }
}

// Given an exact binary float, the DOM keeps its numeric value and the sign of
// zero.
void floats() {
    // Scenario: floats.
    // Given exact binary floating-point fixtures including signed zero.
    // When decode and encode JSON floating-point values.
    // Then representable payloads and the zero sign survive.

    const std::array<std::uint8_t, 3> negative_zero{0xf9, 0x80, 0};
    auto decoded = codecs::decode<json::value>(cbor::format(), negative_zero);
    BOOST_TEST(decoded.has_value());
    if (!decoded) {
        return;
    }
    BOOST_TEST(decoded->is_double());
    BOOST_TEST(std::signbit(decoded->as_double()));
    auto encoded = codecs::encode(cbor::format(), *decoded);
    BOOST_TEST(encoded.has_value());
    const std::vector<std::uint8_t> expected{0xfb, 0x80, 0, 0, 0, 0, 0, 0, 0};
    if (encoded) {
        BOOST_TEST(*encoded == expected);
    }
}

// Given explicit storage, every published DOM node uses that memory resource.
void explicit_storage() {
    // Scenario: explicit storage.
    // Given a recording JSON memory resource.
    // When materialize nested JSON with an explicit storage context.
    // Then every resulting container uses the selected resource.

    struct counting_resource final : boost::container::pmr::memory_resource {
        unsigned calls{};
        json::storage_ptr upstream{};

    protected:
        void* do_allocate(std::size_t bytes, std::size_t alignment) override {
            ++calls;
            return upstream->allocate(bytes, alignment);
        }

        void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
            upstream->deallocate(p, bytes, alignment);
        }

        [[nodiscard]] bool do_is_equal(
            boost::container::pmr::memory_resource const& other) const noexcept override {
            return this == &other;
        }
    } resource;

    cbor::adapters::boost_json_context context;
    context.storage = json::storage_ptr(&resource);
    auto const format = cbor::adapters::with_context(cbor::format(), context);
    const std::vector<std::uint8_t> input{
        0xa1, 0x61, 'a', 0x81, 0x78, 0x18, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i',
        'j',  'k',  'l', 'm',  'n',  'o',  'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x',
    };
    auto decoded = codecs::decode<json::value>(format, input);
    BOOST_TEST(decoded.has_value());
    if (!decoded) {
        return;
    }
    BOOST_TEST(resource.calls > 0);
    BOOST_TEST(decoded->storage().get() == &resource);
    auto const& stored_array = decoded->as_object().at("a");
    BOOST_TEST(stored_array.storage().get() == &resource);
    BOOST_TEST(decoded->as_object().at("a").as_array()[0].storage().get() == &resource);
}

// Given explicit sort/key arenas, deterministic map encoding orders encoded
// text keys.
void deterministic_sorting() {
    // Scenario: deterministic sorting.
    // Given an unordered object and explicit sorting/key storage.
    // When encode with a deterministic profile.
    // Then the wire keys follow the selected order.

    json::object const input{{"z", 0}, {"aa", 1}, {"a", 2}};
    cbor::format base;
    base.encoding.profile = cbor::encoding_profile::rfc8949_core_deterministic;
    std::array<std::uint8_t, 32> key_bytes{};
    std::array<std::size_t, 3> order{};
    base.workspace = {key_bytes};
    cbor::adapters::boost_json_context context;
    context.map_order = order;
    auto const format = cbor::adapters::with_context(base, context);
    auto encoded = codecs::encode(format, input);
    BOOST_TEST(encoded.has_value());
    const std::vector<std::uint8_t> expected{0xa3, 0x61, 'a', 2, 0x61, 'z', 0, 0x62, 'a', 'a', 1};
    if (encoded) {
        BOOST_TEST(*encoded == expected);
    }
    auto const missing = codecs::encode(base, input);
    BOOST_TEST(!missing);
    if (!missing) {
        BOOST_TEST(missing.error() == cbor::make_error_code(cbor::errc::workspace_too_small));
    }
}

// Given nested sorted maps, each open map retains its own ordering slice until
// it closes.
void nested_sorting() {
    // Scenario: nested sorting.
    // Given nested unordered objects and a limited sorting arena.
    // When encode with insufficient and sufficient simultaneous storage.
    // Then short storage fails and adequate storage produces ordered nested maps.

    json::object const input{
        {"b", json::object{{"z", 0}, {"a", 1}}},
        {"a", json::object{{"m", 2}}},
    };
    cbor::format base;
    base.encoding.profile = cbor::encoding_profile::rfc8949_length_first;
    std::array<std::uint8_t, 32> keys{};
    std::array<std::size_t, 4> order{};
    base.workspace = {keys};
    cbor::adapters::boost_json_context context;
    context.map_order = order;
    auto encoded = codecs::encode(cbor::adapters::with_context(base, context), input);
    BOOST_TEST(encoded.has_value());
    const std::vector<std::uint8_t> expected{
        0xa2, 0x61, 'a', 0xa1, 0x61, 'm', 2, 0x61, 'b', 0xa2, 0x61, 'a', 1, 0x61, 'z', 0,
    };
    if (encoded) {
        BOOST_TEST(*encoded == expected);
    }
    context.map_order = std::span<std::size_t>(order).first(3);
    auto const exhausted = codecs::encode(cbor::adapters::with_context(base, context), input);
    BOOST_TEST(!exhausted);
    if (!exhausted) {
        BOOST_TEST(exhausted.error() == cbor::make_error_code(cbor::errc::workspace_too_small));
    }
}

}  // namespace

int main() {
    nested_sorting();
    structured_values();
    strict_mapping();
    floats();
    explicit_storage();
    deterministic_sorting();
    return boost::report_errors();
}
