// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_BINDING_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_BINDING_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/detail/utf8.hpp>
#include <webcpp/data_formats/ubjson/detail/ieee.hpp>
#include <webcpp/data_formats/ubjson/detail/number.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/events.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/names.hpp>
#include <webcpp/wire/output.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::ubjson::adapters {

/** Override the UBJSON key of one described data member.

    The default null view defers to webcpp::wire::field_name and then to the
    described identifier. A non-null view is written as the exact key,
    including an empty key; it must be valid UTF-8, as every UBJSON key is.
    Specialize it before the first use of the enclosing type.
    @tparam Member Pointer to a described public data member.
*/
template <auto Member>
inline constexpr std::string_view field_name{};

namespace detail {

/** Error code shared by the mapping. */
using code = boost::system::error_code;

/** A machine integer the mapping converts exactly: 8 to 64 bits, not bool or a character. */
template <class T>
concept integer_leaf = integer_target<T>;

/** IEEE binary32 and binary64 values, written with d and D. */
template <class T>
concept float_leaf = std::same_as<T, float> || std::same_as<T, double>;

/** Binary data: UBJSON has no binary type; Draft 12 writes it as `[$U#n`. */
template <class T>
concept binary_leaf = std::same_as<T, std::vector<std::byte>>;

/** Leaves every direction shares: bool, integers, std::byte as an integer
    from 0 to 255, float, double and UTF-8 text. */
template <class T>
concept scalar_leaf = std::same_as<T, bool> || integer_leaf<T> || std::same_as<T, std::byte> ||
                      float_leaf<T> || std::same_as<T, std::string>;

/** Bind UBJSON to the shared Wire schema, for output.

    Records are objects in declaration order whose keys are length-prefixed
    UTF-8 strings without the S marker. std::string is S (valid UTF-8),
    integers use the smallest exact marker, and an unsigned value above the
    int64 range is H with its exact decimal spelling. float and double keep
    their width (d and D), bool is T or F, std::byte is an integer from 0 to
    255 and std::vector<std::byte> is binary data, written as the optimized
    uint8 array `[$U#n` followed by the bytes. Dynamic maps have std::string
    keys. Shared conditions keep the UBJSON codes that already name them.
*/
struct wire_binding {
    /** The UBJSON override wins over webcpp::wire::field_name. */
    template <auto Member>
    static constexpr std::string_view override_name = field_name<Member>;

    /** Check the resolved key before any traversal.
        @param name Resolved name of a record member.
        @return True when the name is UTF-8.
    */
    static constexpr bool valid_name(std::string_view name) noexcept {
        return data_formats::detail::valid_utf8_text(name);
    }

    /** Leaves with an exact UBJSON representation. */
    template <class T>
    static constexpr bool leaf = scalar_leaf<T> || binary_leaf<T>;

    /** Object keys are UTF-8 strings. */
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;

    /** Translate a shared condition into the UBJSON code that names it.
        @param why Shared condition.
        @return A webcpp.ubjson code, or the webcpp.wire code for conditions
        UBJSON has no code for (insufficient_buffer, unordered_keys,
        stopped, unsupported_shape).
    */
    static code error(wire::errc why) noexcept {
        switch (why) {
            case wire::errc::type_mismatch: return errc::type_mismatch;
            case wire::errc::integer_overflow: return errc::integer_overflow;
            case wire::errc::missing_field: return errc::missing_field;
            case wire::errc::unknown_field: return errc::unknown_field;
            case wire::errc::duplicate_key: return errc::duplicate_key;
            case wire::errc::sink_rejected: return errc::sink_rejected;
            case wire::errc::unsupported_value: return errc::unsupported_value;
            case wire::errc::invalid_text: return errc::invalid_utf8;
            case wire::errc::invalid_state: return errc::invalid_state;
            case wire::errc::output_limit_exceeded: return errc::output_limit_exceeded;
            case wire::errc::incomplete: return errc::incomplete;
            default: return wire::make_error_code(why);
        }
    }
};

/** Read an integer exactly from a generic event of a UBJSON producer.

    An integer converts with a range check. A high-precision number, as a
    decimal event (integral spelling) or a native `H` event, converts when its
    value is an integer, whatever its spelling, exactly as
    views::value_view::as_integer does.
    @tparam T Integral destination of at most 64 bits.
    @param e Complete event.
    @return The value; type_mismatch, integer_overflow or unsupported_value.
*/
template <integer_leaf T>
boost::system::result<T> read_integer(wire::event const& e) noexcept {
    switch (e.kind) {
        case wire::event_kind::integer: {
            auto const value = wire::to_integer<T>(e);
            if (!value) {
                return wire_binding::error(value.error() == wire::errc::integer_overflow
                                               ? wire::errc::integer_overflow
                                               : wire::errc::type_mismatch);
            }
            return value.unsafe_value();
        }
        case wire::event_kind::decimal:
        case wire::event_kind::native:
            if (e.kind == wire::event_kind::native &&
                e.subtype != static_cast<std::int64_t>(marker::high_precision)) {
                break;
            }
            // The UBJSON producers deliver a number whole; a fragment comes
            // from elsewhere and cannot be converted without staging.
            if (e.partial) {
                return make_error_code(errc::unsupported_value);
            }
            return ubjson::detail::number_to_integer<T>(as_text(e.data));
        default: break;
    }
    return make_error_code(errc::type_mismatch);
}

/** The binding of typed input (wire::typed_reader).

    Binary data retains sequence semantics. A typed parser can supply whole
    runs of an optimized uint8 array, while a cursor supplies each integer.
    Every array of integers in the range 0 to 255 remains admissible.
*/
struct input_binding : wire_binding {
    /** Every leaf of wire_binding except binary data, which is a sequence here. */
    template <class T>
    static constexpr bool leaf = scalar_leaf<T>;

    /** Progress through one byte array, independent of the input split. */
    struct byte_array {
        /** The array header has been accepted. */
        bool open{};
        /** The declared count, when present. */
        std::optional<std::uint64_t> count;
        /** The header permits contiguous uint8 runs. */
        bool bulk{};
    };

    /** Use a single conversion across all the elements of a byte array. */
    template <binary_leaf T>
    using leaf_state = byte_array;

    /** Append a run of octets or one checked integer, up to the array end. */
    static wire::accept accept_leaf(byte_array& state, std::vector<std::byte>& out,
                                    wire::event const& e, code& ec) {
        using enum wire::event_kind;
        if (!state.open) {
            if (e.kind != begin_array) {
                ec = make_error_code(errc::type_mismatch);
                return wire::accept::failed;
            }
            state.open = true;
            state.count = e.count;
            state.bulk = e.count && e.subtype == static_cast<std::int64_t>(marker::uint8);
            out.clear();
        } else if (e.kind == end_array) {
            if (state.count && out.size() != *state.count) {
                ec = make_error_code(errc::invalid_state);
                return wire::accept::failed;
            }
            return wire::accept::complete;
        } else if (state.bulk && e.kind == bytes) {
            if (!state.count || e.data.size() > *state.count - out.size()) {
                ec = make_error_code(errc::invalid_state);
                return wire::accept::failed;
            }
            out.insert(out.end(), e.data.begin(), e.data.end());
        } else {
            if (state.count && out.size() >= *state.count) {
                ec = make_error_code(errc::invalid_state);
                return wire::accept::failed;
            }
            std::byte value{};
            if (accept_leaf(value, e, ec) == wire::accept::failed) {
                return wire::accept::failed;
            }
            out.push_back(value);
        }
        return state.bulk ? wire::accept::pending_bytes : wire::accept::pending;
    }

    /** Convert an integer, a decimal or a high-precision number exactly.
        @tparam T Integral destination.
        @param out Assigned on success.
        @param e Complete event.
        @param ec Set on failure.
        @return complete, or failed with ec set.
    */
    template <integer_leaf T>
    static wire::accept accept_leaf(T& out, wire::event const& e, code& ec) {
        auto const value = read_integer<T>(e);
        if (!value) {
            ec = value.error();
            return wire::accept::failed;
        }
        out = *value;
        return wire::accept::complete;
    }

    /** Convert an integer from 0 to 255 into a byte.
        @param out Assigned on success.
        @param e Complete event.
        @param ec Set on failure.
        @return complete, or failed with ec set.
    */
    static wire::accept accept_leaf(std::byte& out, wire::event const& e, code& ec) {
        auto const value = read_integer<std::uint8_t>(e);
        if (!value) {
            ec = value.error();
            return wire::accept::failed;
        }
        out = static_cast<std::byte>(*value);
        return wire::accept::complete;
    }

    /** Convert d or D by its bits, never through a rounding conversion.

        double takes D unchanged and d widened exactly; float takes d
        unchanged and D only when nothing is lost (unsupported_value
        otherwise). A NaN keeps its payload.
        @tparam T float or double.
        @param out Assigned on success.
        @param e Complete event.
        @param ec Set on failure.
        @return complete, or failed with ec set.
    */
    template <float_leaf T>
    static wire::accept accept_leaf(T& out, wire::event const& e, code& ec) {
        if (e.kind != wire::event_kind::floating || (e.width != 32 && e.width != 64)) {
            ec = make_error_code(errc::type_mismatch);
            return wire::accept::failed;
        }
        if constexpr (std::same_as<T, double>) {
            out = std::bit_cast<double>(e.width == 32 ? ubjson::detail::widen_binary32(
                                                            static_cast<std::uint32_t>(e.argument))
                                                      : e.argument);
        } else if (e.width == 32) {
            out = std::bit_cast<float>(static_cast<std::uint32_t>(e.argument));
        } else {
            auto const narrow = ubjson::detail::exact_binary32(e.argument);
            if (!narrow) {
                ec = make_error_code(errc::unsupported_value);
                return wire::accept::failed;
            }
            out = std::bit_cast<float>(*narrow);
        }
        return wire::accept::complete;
    }
};

/** Present a UBJSON encoder as a Wire structural writer.

    Every Wire operation maps to exactly one encoder operation. Records,
    sized sequences and sized maps are counted containers (`{#n`, `[#n`),
    whose end writes nothing; a range without a known size is an unsized
    container closed by `]` or `}`. Records keep declaration order and maps
    their iteration order.
    @tparam Encoder A ubjson::encoder over any sink.
*/
template <class Encoder>
struct wire_writer {
    /** The encoder's result type. */
    using result_type = Encoder::result_type;

    /** Encoder borrowed for one step. */
    Encoder& out;

    /** Open a record of n fields as a counted object.
        @param n Field count.
        @return The encoder's result.
    */
    result_type begin_record(std::size_t n) { return out.begin_object({n, marker::none}); }

    /** Write a record key.
        @param name Resolved key.
        @return The encoder's result.
    */
    result_type field(std::string_view name) { return out.key(name); }

    /** Close a record.
        @return The encoder's result.
    */
    result_type end_record() { return out.end_object(); }

    /** Open a sequence, counted when its size is known.
        @param n Element count, when known.
        @return The encoder's result.
    */
    result_type begin_sequence(std::optional<std::size_t> n) { return out.begin_array(header(n)); }

    /** Close a sequence.
        @return The encoder's result.
    */
    result_type end_sequence() { return out.end_array(); }

    /** Open a dynamic map, counted when its size is known.
        @param n Pair count, when known.
        @return The encoder's result.
    */
    result_type begin_map(std::optional<std::size_t> n) { return out.begin_object(header(n)); }

    /** Close a dynamic map.
        @return The encoder's result.
    */
    result_type end_map() { return out.end_object(); }

    /** Write a dynamic key.
        @param key UTF-8 key.
        @return The encoder's result.
    */
    result_type map_key(std::string const& key) { return out.key(key); }

    /** Write one leaf with its UBJSON representation.
        @tparam T A leaf of wire_binding.
        @param value The value.
        @return The encoder's result.
    */
    template <class T>
    result_type leaf(T const& value) {
        if constexpr (std::same_as<T, bool>) {
            return out.boolean(value);
        } else if constexpr (std::same_as<T, std::byte>) {
            return out.integer(std::to_integer<std::uint8_t>(value));
        } else if constexpr (integer_leaf<T>) {
            return out.integer(value);
        } else if constexpr (std::same_as<T, float>) {
            return out.float32(value);
        } else if constexpr (std::same_as<T, double>) {
            return out.float64(value);
        } else if constexpr (std::same_as<T, std::string>) {
            return out.string(value);
        } else {
            static_assert(binary_leaf<T>);
            return out.uint8_array(byte_view(value.data(), value.size()));
        }
    }

private:
    static container_header header(std::optional<std::size_t> n) noexcept {
        if (n) {
            return {.count = static_cast<std::uint64_t>(*n), .type = marker::none};
        }
        return {};
    }
};

}  // namespace detail

/** A value with a finite UBJSON mapping through Wire: a supported leaf, a
    described record, a sequence or a map with std::string keys, nested.
    @tparam T Candidate source type.
*/
template <class T>
concept source = wire::source_for<T, detail::wire_binding>;

/** A value whose schema supports checked UBJSON input through Wire.
    @tparam T Candidate destination type.
*/
template <class T>
concept destination = wire::destination_for<T, detail::input_binding>;

/** The Wire visitor that fills a destination from generic UBJSON events.

    Drive it with a cursor through wire::drive, or with a parser through
    adapters::wire_handler. It stops after the root value is complete.
    @tparam T Destination type.
*/
template <destination T>
using typed_reader = wire::typed_reader<T, detail::input_binding>;

}  // namespace webcpp::data_formats::ubjson::adapters

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_BINDING_HPP
