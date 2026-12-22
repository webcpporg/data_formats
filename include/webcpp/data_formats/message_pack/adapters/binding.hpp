// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_BINDING_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_BINDING_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/detail/float.hpp>
#include <webcpp/data_formats/message_pack/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/encoder.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/timestamp.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/names.hpp>
#include <webcpp/wire/output.hpp>
#include <webcpp/wire/schema.hpp>
#include <webcpp/wire/shape.hpp>

#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::message_pack::adapters {

/** Override the MessagePack key of one described data member.

    The default null view defers to webcpp::wire::field_name and then to the
    described identifier. A non-null view is written and matched as the
    exact bytes of a str key, an empty name included. Specialize it before
    the first use of the enclosing type.
    @tparam Member Pointer to a described public data member.
*/
template <auto Member>
inline constexpr std::string_view field_name{};

namespace detail {

/** A machine integer the mapping converts with an exact range check: no
    bool, no character type and at most 64 bits. */
template <class T>
concept integer_leaf = integer_target<T> && sizeof(T) <= 8;

/** IEEE binary32 and binary64 values, each written with its own width. */
template <class T>
concept float_leaf = std::same_as<T, float> || std::same_as<T, double>;

/** The bits of a float leaf in its own width. */
template <float_leaf T>
[[nodiscard]] float_bits bits_of(T value) noexcept {
    if constexpr (std::same_as<T, float>) {
        return {32, std::bit_cast<std::uint32_t>(value)};
    } else {
        return {64, std::bit_cast<std::uint64_t>(value)};
    }
}

/** Convert raw IEEE bits to a float leaf without rounding.

    double accepts both widths, binary32 widened bit for bit. float accepts
    binary32, and binary64 only when binary32 holds it exactly (a NaN only
    when its payload fits).
    @param bits Width and bits.
    @param out Assigned on success.
    @return Success, or unsupported_value.
*/
template <float_leaf T>
[[nodiscard]] boost::system::error_code read_float(float_bits bits, T& out) noexcept {
    if (bits.width != 32 && bits.width != 64) {
        return make_error_code(errc::unsupported_value);
    }
    if constexpr (std::same_as<T, double>) {
        out = std::bit_cast<double>(bits.width == 32 ? message_pack::detail::widen_binary32(
                                                           static_cast<std::uint32_t>(bits.bits))
                                                     : bits.bits);
    } else {
        if (bits.width == 32) {
            out = std::bit_cast<float>(static_cast<std::uint32_t>(bits.bits));
            return {};
        }
        std::uint32_t narrow = 0;
        if (!message_pack::detail::narrow_exactly(std::bit_cast<double>(bits.bits), narrow)) {
            return make_error_code(errc::unsupported_value);
        }
        out = std::bit_cast<float>(narrow);
    }
    return {};
}

/** Bind MessagePack to the shared Wire schema.

    Records are maps with str keys. std::string is a str, checked as UTF-8
    unless the policy is opaque; std::vector<std::byte> is a bin. Integers
    convert exactly in both directions; float and double keep their width;
    bool is a boolean; message_pack::timestamp is the timestamp extension.
    Dynamic maps have std::string or integer keys. Every shared condition
    reports the MessagePack code of the same name.
    @tparam Text How std::string treats the bytes of a str.
*/
template <text_policy Text>
struct basic_binding {
    /** The MessagePack override wins over webcpp::wire::field_name. */
    template <auto Member>
    static constexpr std::string_view override_name = adapters::field_name<Member>;

    /** Check the resolved key before any traversal.
        @param name Resolved name of a record member.
        @return True when the name is UTF-8 or the text policy accepts opaque bytes.
    */
    static constexpr bool valid_name(std::string_view name) noexcept {
        return Text == text_policy::opaque || data_formats::detail::valid_utf8_text(name);
    }

    /** Leaves with an exact MessagePack representation. */
    template <class T>
    static constexpr bool leaf =
        integer_leaf<T> || float_leaf<T> || std::same_as<T, bool> || std::same_as<T, std::string> ||
        std::same_as<T, std::vector<std::byte>> || std::same_as<T, message_pack::timestamp>;

    /** Dynamic keys are str or integers. */
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string> || integer_leaf<K>;

    /** Validate the complete field name, including skipped or fragmented bytes. */
    using key_state =
        std::conditional_t<Text == text_policy::utf8, message_pack::detail::utf8_stream, void>;

    /** The text policy of std::string. */
    static constexpr text_policy text = Text;

    /** Map a shared condition to the MessagePack code of the same name.
        @param why Shared condition.
        @return A webcpp.message_pack code, or the webcpp.wire code for stopped.
    */
    static boost::system::error_code error(wire::errc why) noexcept {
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
            case wire::errc::insufficient_buffer: return errc::insufficient_buffer;
            case wire::errc::output_limit_exceeded: return errc::output_limit_exceeded;
            case wire::errc::unordered_keys: return errc::unordered_keys;
            case wire::errc::incomplete: return errc::incomplete;
            case wire::errc::unsupported_shape: return errc::unsupported_shape;
            default: return wire::make_error_code(why);
        }
    }

    /** Read a float or a double from a floating event with its exact width and bits.
        @param out Destination.
        @param e Generic event.
        @param ec Set on failure.
        @return complete, or failed with ec set.
    */
    template <float_leaf T>
    static wire::accept accept_leaf(T& out, wire::event const& e, boost::system::error_code& ec) {
        if (e.kind != wire::event_kind::floating) {
            return fail(ec, errc::type_mismatch);
        }
        ec = read_float(float_bits{.width = e.width, .bits = e.argument}, out);
        return ec ? wire::accept::failed : wire::accept::complete;
    }

    /** The length announced by the first fragment of this string. */
    template <class T>
        requires std::same_as<T, std::string>
    using leaf_state = std::optional<std::uint64_t>;

    /** Assemble a str into a std::string and check it when it is complete.

        Fragments follow the convention of message_pack::event::to_wire:
        `count` holds the total payload length and `argument` the payload
        bytes delivered before the fragment, zero for the first one or a
        whole value. The first fragment clears the destination. A fragment
        without a total, one that does not continue the bytes assembled so
        far, or a last fragment that leaves the total unmet is
        invalid_state, so text fragmented by a producer without the
        convention is refused rather than truncated. A complete str is
        checked as UTF-8 under the utf8 policy.
        @param total Length announced by the first fragment, if any.
        @param out Destination.
        @param e Generic event.
        @param ec Set on failure.
        @return pending, complete, or failed with ec set.
    */
    static wire::accept accept_leaf(leaf_state<std::string>& total, std::string& out,
                                    wire::event const& e, boost::system::error_code& ec) {
        if (e.kind != wire::event_kind::text) {
            return fail(ec, errc::type_mismatch);
        }
        if (!fits(e) || e.argument != (total ? out.size() : 0u) || (total && total != e.count)) {
            return fail(ec, errc::invalid_state);
        }
        if (!total) {
            total = e.count;
            out.clear();
        }
        out.append(as_text(e.data));
        if (e.partial) {
            return wire::accept::pending;
        }
        if constexpr (Text == text_policy::utf8) {
            if (!message_pack::detail::valid_utf8(as_bytes(out))) {
                return fail(ec, errc::invalid_utf8);
            }
        }
        return wire::accept::complete;
    }

    /** Read a timestamp extension, checking nanoseconds below one billion.

        A whole extension is decoded at once. Under timestamp_policy::opaque
        with fragmented input a type -1 extension can arrive in fragments,
        which follow the convention of the str overload; the payload, at most
        12 bytes, is held in the destination until the last fragment, which
        is safe because Wire stages a timestamp and assigns the application's
        object only once the value is complete. Acceptance therefore never
        depends on where the input was cut.
        @param out Destination.
        @param e Generic event.
        @param ec Set on failure.
        @return pending, complete, or failed with ec set: type_mismatch for
        another kind or extension type, invalid_timestamp for a bad layout,
        invalid_state for fragments without the convention.
    */
    static wire::accept accept_leaf(message_pack::timestamp& out, wire::event const& e,
                                    boost::system::error_code& ec) {
        if (e.kind != wire::event_kind::extension || e.subtype != timestamp_type) {
            return fail(ec, errc::type_mismatch);
        }
        bool const whole = !e.partial && e.argument == 0 && (!e.count || *e.count == e.data.size());
        if (whole) {
            auto const instant = decode_timestamp(e.data);
            if (!instant) {
                return fail(ec, errc::invalid_timestamp);
            }
            out = *instant;
            return wire::accept::complete;
        }
        if (!e.count || !fits(e)) {
            return fail(ec, errc::invalid_state);
        }
        auto const total = static_cast<std::size_t>(*e.count);
        if (total != 4 && total != 8 && total != 12) {
            return fail(ec, errc::invalid_timestamp);
        }
        auto payload = e.argument == 0 ? std::array<std::byte, 12>{} : held(out);
        std::ranges::copy(e.data, payload.begin() + static_cast<std::ptrdiff_t>(e.argument));
        if (e.partial) {
            out = hold(payload);
            return wire::accept::pending;
        }
        auto const instant = decode_timestamp(byte_view(payload).first(total));
        if (!instant) {
            return fail(ec, errc::invalid_timestamp);
        }
        out = *instant;
        return wire::accept::complete;
    }

private:
    static wire::accept fail(boost::system::error_code& ec, errc why) {
        ec = make_error_code(why);
        return wire::accept::failed;
    }

    // Whether a payload event follows the fragment convention: without a
    // total only a whole value is admitted; with one, the fragment stays
    // within it and the last fragment completes it.
    static bool fits(wire::event const& e) noexcept {
        if (!e.count) {
            return !e.partial && e.argument == 0;
        }
        auto const total = *e.count;
        if (e.argument > total || e.data.size() > total - e.argument) {
            return false;
        }
        return e.partial || e.argument + e.data.size() == total;
    }

    // The payload of a fragmented timestamp held in the staged destination:
    // bytes 0 to 7 in seconds and 8 to 11 in nanoseconds, big-endian.
    static std::array<std::byte, 12> held(message_pack::timestamp const& t) noexcept {
        std::array<std::byte, 12> b{};
        message_pack::detail::store_be(b.data(), static_cast<std::uint64_t>(t.seconds), 8);
        message_pack::detail::store_be(b.data() + 8, t.nanoseconds, 4);
        return b;
    }

    static message_pack::timestamp hold(std::array<std::byte, 12> const& b) noexcept {
        return {
            .seconds = static_cast<std::int64_t>(message_pack::detail::load_be(b.data(), 8)),
            .nanoseconds =
                static_cast<std::uint32_t>(message_pack::detail::load_be(b.data() + 8, 4)),
        };
    }
};

/** MessagePack writes each count before its elements. Input needs no size.
    @tparam Text How std::string treats the bytes of a str.
*/
template <text_policy Text>
struct output_binding : basic_binding<Text> {
    /** Reject output ranges that cannot supply an element count. */
    static constexpr bool sized_ranges_only = true;
};

/** The default output binding: std::string must be UTF-8. */
using wire_binding = output_binding<text_policy::utf8>;

/** The head of a minimal str of a given length.
    @param size Payload length below 2^32.
    @param compatibility Whether str8 is excluded.
    @param head Receives the head.
    @return Head bytes used.
*/
[[nodiscard]] constexpr std::size_t str_head(std::size_t size, bool compatibility,
                                             std::array<std::byte, 9>& head) noexcept {
    if (size <= 31) {
        head[0] = static_cast<std::byte>(0xa0u | size);
        return 1;
    }
    if (size <= 0xff && !compatibility) {
        head[0] = std::byte{0xd9};
        head[1] = static_cast<std::byte>(size);
        return 2;
    }
    if (size <= 0xffff) {
        head[0] = std::byte{0xda};
        message_pack::detail::store_be(head.data() + 1, size, 2);
        return 3;
    }
    head[0] = std::byte{0xdb};
    message_pack::detail::store_be(head.data() + 1, size, 4);
    return 5;
}

/** The minimal encoding of a dynamic key, split into head and payload. */
struct encoded_key {
    /** Marker and fixed fields; a whole integer. */
    std::array<std::byte, 9> head{};
    /** Used head bytes. */
    std::size_t head_size{};
    /** Borrowed payload of a str key. */
    byte_view payload{};
};

/** Encode a str key as the deterministic profile writes it. */
[[nodiscard]] inline encoded_key encode_key(std::string const& key, bool compatibility) noexcept {
    encoded_key k{};
    k.head_size = str_head(key.size(), compatibility, k.head);
    k.payload = as_bytes(key);
    return k;
}

/** Encode an integer key in its minimal format. */
template <integer_leaf K>
[[nodiscard]] encoded_key encode_key(K key, bool /*unused*/) noexcept {
    bool const negative = key < 0;
    auto const bits = negative ? static_cast<std::uint64_t>(static_cast<std::int64_t>(key))
                               : static_cast<std::uint64_t>(key);
    auto const f = message_pack::detail::minimal_integer(negative, bits);
    encoded_key k{};
    k.head_size = head_size(f);
    if (f == format::positive_fixint || f == format::negative_fixint) {
        k.head[0] = static_cast<std::byte>(bits & 0xffu);
    } else {
        k.head[0] = static_cast<std::byte>(message_pack::detail::traits(f).marker);
    }
    message_pack::detail::store_be(k.head.data() + 1, bits, k.head_size - 1);
    return k;
}

/** Order two keys as their complete minimal encodings, as unsigned bytes.

    Two heads with the same first byte have the same length, so comparing
    the heads and then the payloads equals comparing the concatenations.
    @param a First key.
    @param b Second key.
    @param compatibility Whether str8 is excluded.
    @return True if a precedes b.
*/
template <class K>
[[nodiscard]] bool encoded_less(K const& a, K const& b, bool compatibility) noexcept {
    auto const ea = encode_key(a, compatibility);
    auto const eb = encode_key(b, compatibility);
    auto const ha = as_text(byte_view(ea.head.data(), ea.head_size));
    auto const hb = as_text(byte_view(eb.head.data(), eb.head_size));
    if (auto const c = wire::compare_bytes(ha, hb); c != 0) {
        return c < 0;
    }
    return wire::compare_bytes(as_text(ea.payload), as_text(eb.payload)) < 0;
}

/** Present a MessagePack encoder as a Wire structural writer.

    Records and dynamic maps are maps, sequences are arrays; each Wire
    operation is one encoder operation, so the encoder validates the whole
    sequence. MessagePack declares counts up front, so the operations of
    this library accept only sources whose sequences and maps are sized
    ranges (wire_source); a container of unknown size that still reaches
    the writer, through Wire's traversal used directly, is refused with
    unsupported_shape.
    Under the deterministic profile, record keys follow the length-first
    order, which for str keys in minimal formats is exactly the order of
    their encodings, and dynamic keys are sorted by their encodings; the
    encoder checks the order again. Failures found here are recorded in the
    encoder, so they stay sticky.
    @tparam Encoder A message_pack::encoder over any sink.
    @tparam Text How std::string treats the bytes of a str.
*/
template <class Encoder, text_policy Text = text_policy::utf8>
struct wire_writer {
    /** The encoder's result type. */
    using result_type = boost::system::result<void>;

    /** Encoder borrowed for one step. */
    Encoder& out;

    /** Open a record of n fields. */
    result_type begin_record(std::size_t n) { return out.begin_map(n); }

    /** Write a record key as a str. */
    result_type field(std::string_view name) { return out.str(name); }

    /** Close a record. */
    result_type end_record() { return out.end_map(); }

    /** Open an array; its size must be known. */
    result_type begin_sequence(std::optional<std::size_t> n) {
        if (!n) {
            return out.fail(make_error_code(errc::unsupported_shape));
        }
        return out.begin_array(*n);
    }

    /** Close an array. */
    result_type end_sequence() { return out.end_array(); }

    /** Open a dynamic map; its size must be known. */
    result_type begin_map(std::optional<std::size_t> n) {
        if (!n) {
            return out.fail(make_error_code(errc::unsupported_shape));
        }
        return out.begin_map(*n);
    }

    /** Close a dynamic map. */
    result_type end_map() { return out.end_map(); }

    /** Write one leaf with its exact MessagePack representation. */
    template <class T>
    result_type leaf(T const& value) {
        if constexpr (std::same_as<T, bool>) {
            return out.boolean(value);
        } else if constexpr (integer_leaf<T>) {
            return out.integer(value);
        } else if constexpr (std::same_as<T, float>) {
            return out.float32(value);
        } else if constexpr (std::same_as<T, double>) {
            return out.float64(value);
        } else if constexpr (std::same_as<T, std::string>) {
            if constexpr (Text == text_policy::utf8) {
                if (!message_pack::detail::valid_utf8(as_bytes(value))) {
                    return out.fail(make_error_code(errc::invalid_utf8));
                }
            }
            return out.str(value);
        } else if constexpr (std::same_as<T, std::vector<std::byte>>) {
            return out.bin(byte_view(value));
        } else {
            static_assert(std::same_as<T, message_pack::timestamp>);
            return out.timestamp(value);
        }
    }

    /** Write a dynamic key. */
    template <class K>
    result_type map_key(K const& key) {
        return leaf(key);
    }

    /** Declaration order, or the encoded order under the deterministic profile. */
    [[nodiscard]] wire::key_order record_order() const noexcept {
        return out.options().profile == encoding_profile::deterministic
                   ? wire::key_order::length_first
                   : wire::key_order::declaration;
    }

    /** Sort dynamic keys only under the deterministic profile. */
    [[nodiscard]] bool sort_map_keys() const noexcept {
        return out.options().profile == encoding_profile::deterministic;
    }

    /** The order of complete minimal encodings. */
    template <class K>
    [[nodiscard]] bool map_key_less(K const& a, K const& b) const noexcept {
        return encoded_less(a, b, out.options().compatibility);
    }
};

}  // namespace detail

/** A value with a finite MessagePack mapping through Wire.

    Besides Wire's rules, every sequence and map reachable from the type
    must be a sized range, because a MessagePack head declares its count
    before the members: a std::forward_list, or a record holding one, is
    excluded at compile time.
    @tparam T Candidate source type.
    @tparam Text How std::string and record names treat the bytes of a str.
*/
template <class T, text_policy Text = text_policy::utf8>
concept wire_source = wire::source_for<T, detail::output_binding<Text>>;

/** A value whose whole schema supports checked MessagePack input through Wire.
    @tparam T Candidate destination type.
    @tparam Text How std::string and record names treat the bytes of a str.
*/
template <class T, text_policy Text = text_policy::utf8>
concept wire_destination = wire::destination_for<T, detail::basic_binding<Text>>;

/** The Wire visitor that fills a destination from generic MessagePack events.

    Drive it with a cursor through wire::drive, or with parser_for. It
    stops after the root value is complete. Errors use the MessagePack codes.
    A str, bin or ext that arrives in fragments must follow the convention
    of message_pack::event::to_wire (total length in `count`, payload bytes
    before the fragment in `argument`), which every reader of this library
    follows; fragments without it are refused with invalid_state. Under the
    utf8 policy every record name of T must be well-formed UTF-8.
    @tparam T Destination type.
    @tparam Text How std::string treats the bytes of a str.
*/
template <class T, text_policy Text = text_policy::utf8>
    requires wire_destination<T, Text>
using typed_reader = wire::typed_reader<T, detail::basic_binding<Text>>;

/** Write one application value as a complete MessagePack root.

    The traversal submits one encoder operation per step and never builds
    a document. Records keep declaration order, or the encoded order under
    the deterministic profile; maps follow iteration, or the encoded order
    under the deterministic profile. On failure the encoder keeps the first
    error. Under the utf8 policy a record name that is not well-formed
    UTF-8 is a compile-time error.
    @tparam Text How std::string treats the bytes of a str.
    @tparam Sink Encoder sink.
    @tparam T Source type.
    @param encoder Encoder positioned before a root.
    @param source Value kept alive and unchanged during the call.
    @return Success, or the encoder's first failure.
*/
template <text_policy Text = text_policy::utf8, class Sink, wire_source<Text> T>
[[nodiscard]] boost::system::result<void> write(encoder<Sink>& encoder, T const& source) {
    wire::output_traversal<T, detail::output_binding<Text>> traversal(source);
    detail::wire_writer<message_pack::encoder<Sink>, Text> writer{encoder};
    do {
        auto status = traversal(writer);
        if (!status) {
            return status;
        }
    } while (!traversal.done());
    return {};
}

}  // namespace webcpp::data_formats::message_pack::adapters

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_BINDING_HPP
