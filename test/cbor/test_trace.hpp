// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#ifndef WEBCPP_DATA_FORMATS_CBOR_TEST_TRACE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_TEST_TRACE_HPP
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <webcpp/data_formats/cbor/detail/numeric.hpp>
#include <webcpp/data_formats/cbor/events.hpp>

namespace corpus {
/** Materializes checked fixture hex without depending on a production CBOR conversion. */
inline std::vector<std::uint8_t> unhex(std::string_view input) {
    const auto digit = [](char c) -> unsigned {
        if (c >= 'a') {
            return static_cast<unsigned>(c - 'a' + 10);
        }
        if (c >= 'A') {
            return static_cast<unsigned>(c - 'A' + 10);
        }
        return static_cast<unsigned>(c - '0');
    };
    std::vector<std::uint8_t> result;
    result.reserve(input.size() / 2);
    for (std::size_t i = 0; i < input.size(); i += 2) {
        result.push_back(static_cast<std::uint8_t>((digit(input[i]) << 4U) | digit(input[i + 1])));
    }
    return result;
}

/** Normalizes transport fragments while preserving typed scalar and structural events. */
struct trace {
    std::string value;

    void hex(webcpp::data_formats::cbor::bytes_view bytes) {
        constexpr std::string_view digits = "0123456789abcdef";
        for (auto const byte : bytes) {
            value += digits[byte >> 4U];
            value += digits[byte & 15U];
        }
    }

    template <class Traits>
    webcpp::data_formats::cbor::basic_result<webcpp::data_formats::cbor::event_action, Traits>
    operator()(webcpp::data_formats::cbor::basic_event_view<Traits> const& event) {
        namespace cbor = webcpp::data_formats::cbor;
        switch (event.type()) {
            case cbor::event_kind::unsigned_integer:
                value += "u:" + std::to_string(*event.as_uint64()) + ";";
                break;
            case cbor::event_kind::negative_integer:
                value += "n:" + std::to_string(*event.as_uint64()) + ";";
                break;
            case cbor::event_kind::tag:
                value += "tag:" + std::to_string(*event.as_uint64()) + ";";
                break;
            case cbor::event_kind::simple:
                value += "simple:" + std::to_string(*event.as_simple()) + ";";
                break;
            case cbor::event_kind::boolean: value += *event.as_bool() ? "true;" : "false;"; break;
            case cbor::event_kind::null: value += "null;"; break;
            case cbor::event_kind::undefined: value += "undefined;"; break;
            case cbor::event_kind::begin_array: value += "a["; break;
            case cbor::event_kind::end_array: value += ']'; break;
            case cbor::event_kind::begin_map: value += "m{"; break;
            case cbor::event_kind::end_map: value += '}'; break;
            case cbor::event_kind::begin_text: value += "s:"; break;
            case cbor::event_kind::begin_bytes: value += "b:"; break;
            case cbor::event_kind::end_text:
            case cbor::event_kind::end_bytes: value += ';'; break;
            case cbor::event_kind::text_part: {
                auto const text = *event.as_text_part();
                hex({reinterpret_cast<std::uint8_t const*>(text.data()), text.size()});
                break;
            }
            case cbor::event_kind::bytes_part: hex(*event.as_bytes_part()); break;
            case cbor::event_kind::floating_point: {
                const auto bits = cbor::detail::binary64_bits(*event.as_float_bits());
                if ((bits & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL &&
                    (bits & 0xfffffffffffffULL) != 0) {
                    value += "nan;";
                } else {
                    value += "f:";
                    for (unsigned i = 8; i != 0; --i) {
                        const auto byte = static_cast<std::uint8_t>(bits >> ((i - 1) * 8U));
                        hex({&byte, 1});
                    }
                    value += ';';
                }
                break;
            }
            default: break;
        }
        return cbor::event_action::proceed;
    }
};
}  // namespace corpus
#endif  // WEBCPP_DATA_FORMATS_CBOR_TEST_TRACE_HPP
