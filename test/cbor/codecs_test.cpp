// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <type_traits>
#include <webcpp/codecs/base64.hpp>
#include <webcpp/data_formats/cbor/adapters/context.hpp>
#include <webcpp/data_formats/cbor/adapters/diagnostics.hpp>
#include <webcpp/data_formats/cbor/codecs.hpp>

namespace cbor = webcpp::data_formats::cbor;
namespace codecs = webcpp::codecs;

namespace {
struct sample {
    std::uint64_t value;
    bool reject{};
};

struct writing_only {
    std::uint64_t value;
};

struct context {
    std::uint64_t adjustment{};
};

struct large_traits : cbor::default_traits {
    static constexpr std::size_t diagnostic_path_capacity = 24;
};

}  // namespace

namespace webcpp::data_formats::cbor {
template <>
struct value_traits<sample> {
    template <class Encoder, class Context>
    static basic_result<void, typename Encoder::traits_type> write(Encoder& encoder,
                                                                   sample const& value,
                                                                   Context const& selected) {
        using policy = Encoder::traits_type;
        if (value.reject) {
            basic_diagnostic<policy> error;
            error.code = make_error_code(errc::unsupported_representation);
            error.stage = error_stage::conversion;
            for (unsigned i = 0; i < 20; ++i) {
                error.append({path_kind::array_element, i});
            }
            return error;
        }
        std::uint64_t number = value.value;
        if constexpr (requires { selected.adjustment; }) {
            number += selected.adjustment;
        }
        return encoder.unsigned_integer(number);
    }

    template <class Reader, class Context>
    static basic_result<sample, typename Reader::traits_type> read(Reader& reader,
                                                                   Context const& /*unused*/) {
        auto begin = reader.next();
        if (!begin) {
            return begin.error();
        }
        if (!*begin || (*begin)->type() != event_kind::document_begin) {
            return reader.failure(errc::invalid_state);
        }
        auto value = reader.next();
        if (!value) {
            return value.error();
        }
        if (!*value || (*value)->type() != event_kind::unsigned_integer) {
            return reader.failure(errc::unsupported_representation);
        }
        const auto number = (*value)->as_uint64();
        if (!number) {
            return number.error();
        }
        return sample{*number};
    }
};

template <>
struct value_traits<writing_only> {
    template <class Encoder, class Context>
    static auto write(Encoder& encoder, writing_only const& value, Context const& /*unused*/) {
        return encoder.unsigned_integer(value.value);
    }
};
}  // namespace webcpp::data_formats::cbor

static_assert(codecs::encodable<sample, cbor::format>);
static_assert(codecs::decodable<sample, cbor::format>);
static_assert(codecs::encodable<writing_only, cbor::format>);
static_assert(!codecs::decodable<writing_only, cbor::format>);

namespace {
// Given a value_traits specialization, codecs is the only whole-value conversion entry.
void values() {
    // Scenario: values.
    // Given a custom value_traits specialization and literal bytes.
    // When convert through the public codecs entries.
    // Then the type is encoded and decoded without an intermediate DOM.

    auto encoded = codecs::encode(cbor::format(), sample{.value = 42});
    BOOST_TEST(encoded.has_value());
    if (!encoded) {
        return;
    }
    BOOST_TEST_EQ(encoded->size(), 2U);
    BOOST_TEST_EQ((*encoded)[0], 0x18);
    BOOST_TEST_EQ((*encoded)[1], 0x2a);
    const std::array<std::uint8_t, 2> input{0x18, 0x2a};
    auto decoded = codecs::decode<sample>(cbor::format(), input);
    BOOST_TEST(decoded.has_value());
    if (decoded) {
        BOOST_TEST_EQ(decoded->value, 42U);
    }
}

// Given stale diagnostics, even preflight rejection clears them at the public operation boundary.
void diagnostic_entry() {
    // Scenario: diagnostic entry.
    // Given a stale collector and native/preflight failures.
    // When run public conversions and a pure size query.
    // Then entry clears once, native errors publish, and sizing preserves observation.

    std::optional<cbor::diagnostic> collector{cbor::diagnostic{}};
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    BOOST_TEST_EQ(codecs::encoded_size(format, sample{42}), 2U);
    BOOST_TEST(collector.has_value());
    std::array<std::uint8_t, 1> output{0xaa};
    auto const short_output =
        codecs::encode(format, sample{.value = 42}, cbor::writable_bytes(output));
    BOOST_TEST(!short_output);
    BOOST_TEST(!collector);
    BOOST_TEST_EQ(output[0], 0xaa);
    collector = cbor::diagnostic{};
    auto const short_token =
        codecs::encode(format, sample{.value = 42}, codecs::tokens::fixed<1>{});
    BOOST_TEST(!short_token);
    BOOST_TEST(!collector);
    auto const invalid = codecs::encode(format, sample{.value = 42, .reject = true});
    BOOST_TEST(!invalid);
    BOOST_TEST(collector.has_value());
    if (collector) {
        BOOST_TEST(collector->code ==
                   cbor::make_error_code(cbor::errc::unsupported_representation));
    }
    auto const valid = codecs::encode(format, sample{.value = 42}, codecs::tokens::automatic{});
    BOOST_TEST(valid.has_value());
    BOOST_TEST(!collector);
    const std::array<std::uint8_t, 1> wrong{0xf6};
    auto const rejected = codecs::decode<sample>(format, wrong);
    BOOST_TEST(!rejected);
    BOOST_TEST(collector.has_value());
    if (collector) {
        BOOST_TEST_EQ(*collector->offset, 0U);
    }
}

// Given custom capacities and both wrapper orders, diagnostics and context survive unchanged.
void composition() {
    // Scenario: composition.
    // Given custom traits, context and both adapter orders.
    // When compose formats and encode through an outer codec.
    // Then context and complete diagnostic capacity survive forwarding.

    using format_type = cbor::basic_format<cbor::empty_context, large_traits>;
    std::optional<cbor::basic_diagnostic<large_traits>> collector;
    auto const inner = cbor::adapters::with_diagnostics(format_type(), collector);
    auto const outer = cbor::adapters::with_context(inner, context{2});
    static_assert(
        std::same_as<decltype(outer)::diagnostic_type, cbor::basic_diagnostic<large_traits>>);
    auto encoded = codecs::encode(outer, sample{.value = 40});
    BOOST_TEST(encoded.has_value());
    if (encoded) {
        BOOST_TEST_EQ((*encoded)[1], 42U);
    }
    auto const rejected = codecs::encode(outer, sample{.value = 0, .reject = true});
    BOOST_TEST(!rejected);
    BOOST_TEST(collector.has_value());
    if (collector) {
        BOOST_TEST_EQ(collector->path_size, 20U);
        BOOST_TEST(!collector->path_truncated);
    }
    auto const reversed = cbor::adapters::with_diagnostics(
        cbor::adapters::with_context(format_type(), context{2}), collector);
    auto other = codecs::encode(reversed, sample{.value = 40});
    BOOST_TEST(other.has_value());
    BOOST_TEST(!collector);
    if (other) {
        BOOST_TEST_EQ((*other)[1], 42U);
    }
    collector = cbor::basic_diagnostic<large_traits>{};
    auto const chain = codecs::over{codecs::formats::base64, reversed};
    auto const text = codecs::encode(chain, sample{.value = 42});
    BOOST_TEST(text.has_value());
    BOOST_TEST(!collector);
}

// Given a public conversion forwarded through adapters, entry occurs exactly once.
void exactly_once() {
    // Scenario: exactly once.
    // Given a format that counts operation entry.
    // When invoke direct and composed public conversions.
    // Then entry executes once per conversion and never for a size query.

    struct counted_format : cbor::format {
        unsigned* entries;

        explicit counted_format(unsigned& count) : entries(&count) {}

        // This test intentionally replaces the nonvirtual format hook to count public entries.
        // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method)
        void begin_operation() const noexcept { ++*entries; }
    };

    unsigned entries = 0;
    std::optional<cbor::diagnostic> collector;
    auto const format = cbor::adapters::with_diagnostics(counted_format(entries), collector);
    BOOST_TEST_EQ(codecs::encoded_size(format, sample{42}), 2U);
    BOOST_TEST_EQ(entries, 0U);
    BOOST_TEST(codecs::encode(format, sample{42}, codecs::tokens::automatic{}).has_value());
    BOOST_TEST_EQ(entries, 1U);
    std::array<std::uint8_t, 1> short_output{};
    BOOST_TEST(!codecs::encode(format, sample{42}, cbor::writable_bytes(short_output)));
    BOOST_TEST_EQ(entries, 2U);
    const std::array<std::uint8_t, 1> input{0};
    BOOST_TEST(codecs::decode<sample>(format, input).has_value());
    BOOST_TEST_EQ(entries, 3U);
    auto const chain = codecs::over{codecs::formats::base64, format};
    BOOST_TEST(codecs::encode(chain, sample{42}).has_value());
    BOOST_TEST_EQ(entries, 4U);
}

// Given a standalone size query through a composed codec, failure cannot publish a conversion.
void composed_size_diagnostic() {
    // Scenario: composed size diagnostic.
    // Given a retained diagnostic and a failing intermediate value.
    // When query encoded size through an outer codec.
    // Then the prior collector stays unchanged.

    std::optional<cbor::diagnostic> collector{cbor::diagnostic{}};
    collector->code = cbor::make_error_code(cbor::errc::depth_limit);
    auto const format = cbor::adapters::with_diagnostics(cbor::format(), collector);
    auto const chain = codecs::over{codecs::formats::base64, format};
    BOOST_TEST_EQ(codecs::encoded_size(chain, sample{0, true}), 0U);
    BOOST_TEST(collector.has_value());
    if (collector) {
        BOOST_TEST(collector->code == cbor::make_error_code(cbor::errc::depth_limit));
    }
}

}  // namespace

int main() {
    exactly_once();
    composed_size_diagnostic();
    values();
    diagnostic_entry();
    composition();
    return boost::report_errors();
}
