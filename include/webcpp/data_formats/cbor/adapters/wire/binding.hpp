// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_BINDING_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_BINDING_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/numeric.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>
#include <webcpp/data_formats/cbor/error.hpp>
#include <webcpp/data_formats/cbor/types.hpp>
#include <webcpp/data_formats/detail/utf8.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/names.hpp>
#include <webcpp/wire/output.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/system/error_code.hpp>

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::cbor::adapters {

/** Override the CBOR key of one described data member.

    The default null view defers to webcpp::wire::field_name and then to the
    described identifier. A non-null view selects a definite UTF-8 text key.
    Specialize it before the first use of the enclosing type.
    @tparam Member Pointer to a described public data member.
*/
template <auto Member>
inline constexpr std::string_view field_name{};

namespace detail {

/** A machine integer the mapping converts with an exact range check. */
template <class T>
concept integer_leaf =
    std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> &&
    !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> && !std::same_as<T, char16_t> &&
    !std::same_as<T, char32_t> && std::same_as<T, std::remove_cv_t<T>> && sizeof(T) <= 8;

/** A binary payload: CBOR byte strings map to vectors of std::byte. */
template <class T>
concept byte_leaf = std::same_as<T, std::vector<std::byte>>;

/** IEEE binary32 and binary64 values. */
template <class T>
concept float_leaf = std::same_as<T, float> || std::same_as<T, double>;

/** Returns the exact binary32 pattern of a value, or nothing when it would round.

    Widening from binary16 is always exact. A binary64 value narrows only when
    it is exactly representable; a NaN narrows only when its payload fits.
    @param value Raw IEEE width and bits.
    @return The binary32 bits, or nullopt when narrowing would lose information.
*/
inline std::optional<std::uint32_t> exact_binary32(float_bits value) noexcept {
    if (value.width == float_width::binary32) {
        return static_cast<std::uint32_t>(value.bits);
    }
    const auto wide = cbor::detail::binary64_bits(value);
    const auto sign = static_cast<std::uint32_t>(wide >> 63U) << 31U;
    const auto exponent = (wide >> 52U) & 0x7ffU;
    const auto fraction = wide & ((std::uint64_t{1} << 52U) - 1U);
    if (exponent == 0x7ffU) {
        // Infinity, or a NaN whose payload lies within binary32 precision.
        if ((fraction & ((std::uint64_t{1} << 29U) - 1U)) != 0) {
            return std::nullopt;
        }
        return sign | 0x7f800000U | static_cast<std::uint32_t>(fraction >> 29U);
    }
    const auto finite = std::bit_cast<double>(wide);
    const auto narrowed = static_cast<float>(finite);
    if (static_cast<double>(narrowed) != finite) {
        return std::nullopt;
    }
    return std::bit_cast<std::uint32_t>(narrowed);
}

/** Converts raw IEEE bits to a machine float without rounding.

    double accepts every width exactly, including NaN payloads. float accepts
    binary16 and binary32 exactly and binary64 only when exact.
    @tparam T float or double.
    @param value Raw IEEE width and bits.
    @param out Assigned on success.
    @return Success, or the CBOR condition for a value float cannot hold.
*/
template <float_leaf T>
boost::system::error_code read_float(float_bits value, T& out) noexcept {
    if constexpr (std::same_as<T, double>) {
        out = std::bit_cast<double>(cbor::detail::binary64_bits(value));
        return {};
    } else {
        const auto bits = exact_binary32(value);
        if (!bits) {
            return make_error_code(errc::unsupported_representation);
        }
        out = std::bit_cast<float>(*bits);
        return {};
    }
}

/** Bind CBOR to the shared Wire schema.

    std::string is UTF-8 text (major type 3), std::vector<std::byte> a byte
    string, integers use major types 0 and 1 exactly, bool is a simple value
    and float and double keep their IEEE width. Records are maps with text
    keys. Dynamic maps have text, integer or byte string keys. Tags have no
    application mapping: a tagged item never initializes a destination.
*/
struct wire_binding {
    /** The CBOR override wins over webcpp::wire::field_name. */
    template <auto Member>
    static constexpr std::string_view override_name = field_name<Member>;

    /** Check the resolved key before any traversal.
        @param name Resolved name of a record member.
        @return True when the name is UTF-8.
    */
    static constexpr bool valid_name(std::string_view name) noexcept {
        return data_formats::detail::valid_utf8_text(name);
    }

    /** Leaves with an exact CBOR representation. */
    template <class T>
    static constexpr bool leaf = integer_leaf<T> || byte_leaf<T> || float_leaf<T> ||
                                 std::same_as<T, bool> || std::same_as<T, std::string>;

    /** Dynamic keys are text, integers or byte strings. */
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string> || integer_leaf<K> || byte_leaf<K>;

    /** Map shared conditions to the CBOR codes that already name them.
        @param why Shared condition.
        @return A webcpp.cbor code, or the webcpp.wire code for conditions CBOR lacks.
    */
    static boost::system::error_code error(wire::errc why) noexcept {
        switch (why) {
            case wire::errc::type_mismatch: return errc::type_mismatch;
            case wire::errc::integer_overflow: return errc::number_out_of_range;
            case wire::errc::duplicate_key: return errc::duplicate_key;
            case wire::errc::invalid_text: return errc::invalid_utf8;
            case wire::errc::insufficient_buffer: return errc::output_too_small;
            case wire::errc::invalid_state: return errc::invalid_state;
            case wire::errc::unsupported_value: return errc::unsupported_representation;
            case wire::errc::output_limit_exceeded: return errc::size_limit;
            case wire::errc::unordered_keys: return errc::non_deterministic_encoding;
            case wire::errc::incomplete: return errc::unexpected_eof;
            default: return wire::make_error_code(why);
        }
    }

    /** Read a float from a floating event with its exact width and bits.
        @tparam T float or double.
        @param out Destination.
        @param e Generic event.
        @param ec Set on failure.
        @return complete, or failed with ec set.
    */
    template <float_leaf T>
    static wire::accept accept_leaf(T& out, wire::event const& e, boost::system::error_code& ec) {
        if (e.kind != wire::event_kind::floating) {
            ec = make_error_code(errc::type_mismatch);
            return wire::accept::failed;
        }
        float_bits bits{.width = float_width::binary64, .bits = e.argument};
        if (e.width == 16) {
            bits.width = float_width::binary16;
        } else if (e.width == 32) {
            bits.width = float_width::binary32;
        } else if (e.width != 64) {
            ec = make_error_code(errc::unsupported_representation);
            return wire::accept::failed;
        }
        if (!cbor::detail::valid_float_bits(bits)) {
            ec = make_error_code(errc::unsupported_representation);
            return wire::accept::failed;
        }
        ec = read_float(bits, out);
        return ec ? wire::accept::failed : wire::accept::complete;
    }
};

/** The preferred head of a definite item, for comparing encoded keys. */
struct key_head {
    /** Initial byte and argument. */
    std::array<char, 9> bytes{};
    /** Used bytes. */
    std::size_t size{};

    /** Encode a major type and argument in preferred serialization.
        @param major Major type 0 to 7.
        @param argument Unsigned argument.
    */
    key_head(std::uint8_t major, std::uint64_t argument) noexcept {
        const auto base = static_cast<unsigned>(major) << 5U;
        if (argument < 24) {
            bytes[0] = static_cast<char>(base | argument);
            size = 1;
            return;
        }
        std::size_t width = 8;
        unsigned additional = 27;
        if (argument <= 0xff) {
            width = 1;
            additional = 24;
        } else if (argument <= 0xffff) {
            width = 2;
            additional = 25;
        } else if (argument <= 0xffffffffULL) {
            width = 4;
            additional = 26;
        }
        bytes[0] = static_cast<char>(base | additional);
        for (std::size_t i = 0; i < width; ++i) {
            bytes[1 + i] = static_cast<char>(argument >> ((width - 1 - i) * 8U));
        }
        size = 1 + width;
    }

    /** The encoded head. */
    [[nodiscard]] std::string_view view() const noexcept { return {bytes.data(), size}; }
};

/** The preferred encoding of a dynamic key, split into head and payload. */
struct encoded_key {
    /** Initial byte and argument. */
    key_head head;
    /** String payload, empty for integers. */
    std::string_view payload;
};

/** Encode a text key. */
inline encoded_key encode_key(std::string const& text) noexcept {
    return {.head = {3, text.size()}, .payload = text};
}

/** Encode a byte string key. */
inline encoded_key encode_key(std::vector<std::byte> const& bytes) noexcept {
    return {
        .head = {2, bytes.size()},
        .payload = std::string_view(reinterpret_cast<char const*>(bytes.data()), bytes.size()),
    };
}

/** Encode an integer key. */
template <integer_leaf K>
encoded_key encode_key(K value) noexcept {
    if constexpr (std::is_signed_v<K>) {
        if (value < 0) {
            return {.head = {1, static_cast<std::uint64_t>(-(value + 1))}, .payload = {}};
        }
    }
    return {.head = {0, static_cast<std::uint64_t>(value)}, .payload = {}};
}

/** Order two keys as their complete preferred encodings under a profile.

    Core deterministic compares the encodings as unsigned bytes; length-first
    compares their lengths first. Two different heads never share a prefix,
    because their initial bytes differ, so comparing heads and then payloads
    equals comparing the concatenations.
    @param a First key.
    @param b Second key.
    @param profile A deterministic profile.
    @return True if a precedes b.
*/
template <class K>
bool encoded_less(K const& a, K const& b, encoding_profile profile) noexcept {
    const auto ea = encode_key(a);
    const auto eb = encode_key(b);
    if (profile == encoding_profile::rfc8949_length_first) {
        const auto la = ea.head.size + ea.payload.size();
        const auto lb = eb.head.size + eb.payload.size();
        if (la != lb) {
            return la < lb;
        }
    }
    if (const auto c = wire::compare_bytes(ea.head.view(), eb.head.view()); c != 0) {
        return c < 0;
    }
    return wire::compare_bytes(ea.payload, eb.payload) < 0;
}

/** Present a CBOR encoder as a Wire structural writer.

    Records and maps are definite maps. Sequences are definite arrays when the
    size is known and indefinite otherwise, which deterministic profiles
    refuse. Under a deterministic profile, record keys use the length-first
    permutation, which equals both RFC 8949 orders for definite text keys, and
    dynamic keys are sorted by their complete encodings. The encoder checks
    the order again.
    @tparam Encoder A CBOR basic_encoder.
    @tparam Status The full result for a pull serializer, or bool for a
        complete write whose encoder already retains the first failure.
*/
template <class Encoder, class Status = basic_result<void, typename Encoder::traits_type>>
struct wire_writer {
    /** The result passed to the traversal. */
    using result_type = Status;
    /** Encoder borrowed for one step. */
    Encoder& out;

    /** Open a record of n fields. */
    result_type begin_record(std::size_t n) { return result_type(out.begin_map(n)); }

    /** Write a record key. */
    result_type field(std::string_view name) { return result_type(out.text(name)); }

    /** Close a record. */
    result_type end_record() { return result_type(out.end_map()); }

    /** Open a sequence. */
    result_type begin_sequence(std::optional<std::size_t> n) {
        return result_type(n ? out.begin_array(*n) : out.begin_array(indefinite));
    }

    /** Close a sequence. */
    result_type end_sequence() { return result_type(out.end_array()); }

    /** Open a dynamic map. */
    result_type begin_map(std::optional<std::size_t> n) {
        return result_type(n ? out.begin_map(*n) : out.begin_map(indefinite));
    }

    /** Close a dynamic map. */
    result_type end_map() { return result_type(out.end_map()); }

    /** Write one leaf with its exact CBOR representation. */
    template <class T>
    result_type leaf(T const& value) {
        if constexpr (std::same_as<T, bool>) {
            return result_type(out.boolean(value));
        } else if constexpr (integer_leaf<T>) {
            if constexpr (std::is_signed_v<T>) {
                if (value < 0) {
                    return result_type(
                        out.negative_integer(static_cast<std::uint64_t>(-(value + 1))));
                }
            }
            return result_type(out.unsigned_integer(static_cast<std::uint64_t>(value)));
        } else if constexpr (std::same_as<T, std::string>) {
            return result_type(out.text(value));
        } else if constexpr (std::same_as<T, double>) {
            return result_type(
                out.floating_point({float_width::binary64, std::bit_cast<std::uint64_t>(value)}));
        } else if constexpr (std::same_as<T, float>) {
            return result_type(
                out.floating_point({float_width::binary32, std::bit_cast<std::uint32_t>(value)}));
        } else {
            static_assert(byte_leaf<T>);
            return result_type(out.bytes(
                bytes_view(reinterpret_cast<std::uint8_t const*>(value.data()), value.size())));
        }
    }

    /** Write a dynamic key. */
    template <class K>
    result_type map_key(K const& key) {
        return leaf(key);
    }

    /** Declaration order in the general profile, otherwise the canonical order. */
    [[nodiscard]] wire::key_order record_order() const noexcept {
        return out.profile() == encoding_profile::general ? wire::key_order::declaration
                                                          : wire::key_order::length_first;
    }

    /** Sort dynamic keys only under a deterministic profile. */
    [[nodiscard]] bool sort_map_keys() const noexcept {
        return out.profile() != encoding_profile::general;
    }

    /** The profile's order of complete encoded keys. */
    template <class K>
    [[nodiscard]] bool map_key_less(K const& a, K const& b) const noexcept {
        return encoded_less(a, b, out.profile());
    }
};

}  // namespace detail

/** A value with a finite CBOR mapping through Wire.
    @tparam T Candidate source type.
*/
template <class T>
concept wire_source = wire::source_for<T, detail::wire_binding>;

/** A value whose schema supports checked CBOR input through Wire.
    @tparam T Candidate destination type.
*/
template <class T>
concept wire_destination = wire::destination_for<T, detail::wire_binding>;

/** The Wire visitor that fills a destination from generic CBOR events.

    Drive it with a parser through wire_handler or with a wire_cursor. It
    stops after the root value is complete.
    @tparam T Destination type.
*/
template <wire_destination T>
using typed_reader = wire::typed_reader<T, detail::wire_binding>;

/** Write one application value as a complete CBOR root.

    The traversal submits one encoder operation per step and never builds a
    document. The encoder's profile selects the record and map key order. The
    root is complete on success; call the encoder's finish to commit it.
    @tparam Sink Encoder sink.
    @tparam Traits Encoder capacities.
    @tparam T Source type.
    @param encoder Encoder positioned before a root.
    @param source Value kept alive and unchanged during the call.
    @return Success, or the encoder's first diagnostic.
*/
template <class Sink, class Traits, wire_source T>
[[nodiscard]] basic_result<void, Traits> write(basic_encoder<Sink, Traits>& encoder,
                                               T const& source) {
    wire::output_traversal<T, detail::wire_binding> traversal(source);
    detail::wire_writer<basic_encoder<Sink, Traits>, bool> writer{encoder};
    do {
        if (!traversal(writer)) {
            // finish returns the sticky failure before checking container balance.
            return encoder.finish().error();
        }
    } while (!traversal.done());
    return {};
}

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_BINDING_HPP
