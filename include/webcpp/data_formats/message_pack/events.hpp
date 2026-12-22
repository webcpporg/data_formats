// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_EVENTS_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/detail/float.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <webcpp/wire/event.hpp>

#include <boost/system/result.hpp>

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::message_pack {

/** Where a value occurs in its parent: root, array element, map key or map value. */
using wire::position;

/** The native events of the recognizer. */
enum class event_kind : std::uint8_t {
    /** Nil. */
    nil,
    /** A boolean in `bits` (0 or 1). */
    boolean,
    /** An integer: two's complement `bits` when `negative`, else unsigned `bits`. */
    integer,
    /** An IEEE value: the raw bits of the format's width in `bits`. */
    floating,
    /** A str payload or one fragment of it in `data`. */
    str,
    /** A bin payload or one fragment of it in `data`. */
    bin,
    /** An ext payload or one fragment of it in `data`, type in `ext_type`. */
    ext,
    /** An array header with its element count in `size`. */
    begin_array,
    /** The end of an array, after its last element; it consumes no byte. */
    end_array,
    /** A map header with its pair count in `size`. */
    begin_map,
    /** The end of a map, after its last value; it consumes no byte. */
    end_map,
};

/** A machine type an integer event converts to exactly.
    @tparam T Candidate type: an integral type other than bool and the character types.
*/
template <class T>
concept integer_target =
    std::integral<T> && std::same_as<T, std::remove_cv_t<T>> && !std::same_as<T, bool> &&
    !std::same_as<T, char> && !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> &&
    !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

/** One native event, valid until the producing parser or cursor advances.

    The structure is small and trivially copyable. Payload bytes are
    borrowed: from the cursor's or view's stable input, or, for a parser,
    from the caller's fragment or the parser's own scratch for the duration
    of the callback. Every legal MessagePack value is expressed exactly,
    including the wire format of each token.
*/
struct event {
    /** What the event denotes. */
    event_kind kind{};
    /** The wire format of the token; for an end event, of the container it closes. */
    message_pack::format format{};
    /** Where the value occurs in its parent; an end event repeats its container's. */
    position where{};
    /** More fragments of the same str, bin or ext payload follow. */
    bool partial{};
    /** The integer is negative and `bits` holds its two's complement. */
    bool negative{};
    /** The signed extension type. */
    std::int8_t ext_type{};
    /** Number of open containers around the value, zero for a root. */
    std::uint32_t depth{};
    /** Declared element or pair count, or the total payload length. */
    std::uint32_t size{};
    /** Payload bytes delivered for this value before this fragment. */
    std::uint32_t fragment_offset{};
    /** Integer bits, boolean value, or raw IEEE bits. */
    std::uint64_t bits{};
    /** Borrowed payload bytes of a str, bin or ext fragment. */
    byte_view data{};
    /** Absolute offset of the token's marker; for an end event, of the byte after the container. */
    std::size_t offset{};

    /** Convert an integer event to a machine type with an exact range check.
        @tparam T Integral destination other than bool and character types.
        @return The value, type_mismatch for another kind, or integer_overflow.
    */
    template <integer_target T>
    [[nodiscard]] boost::system::result<T> to_integer() const noexcept {
        if (kind != event_kind::integer) {
            return make_error_code(errc::type_mismatch);
        }
        if (negative) {
            auto const value = static_cast<std::int64_t>(bits);
            if (!std::in_range<T>(value)) {
                return make_error_code(errc::integer_overflow);
            }
            return static_cast<T>(value);
        }
        if (!std::in_range<T>(bits)) {
            return make_error_code(errc::integer_overflow);
        }
        return static_cast<T>(bits);
    }

    /** The IEEE width of a floating event.
        @return 32 or 64, or zero for another kind.
    */
    [[nodiscard]] std::uint8_t width() const noexcept {
        if (kind != event_kind::floating) {
            return 0;
        }
        return format == message_pack::format::float32 ? 32 : 64;
    }

    /** The value of a floating event as a double, binary32 widened exactly.

        The widening is bit for bit, so a binary32 NaN keeps its sign, quiet
        bit and payload; `bits` still holds the original pattern.
        @return The value.
    */
    [[nodiscard]] double number() const noexcept {
        if (format == message_pack::format::float32) {
            return std::bit_cast<double>(detail::widen_binary32(static_cast<std::uint32_t>(bits)));
        }
        return std::bit_cast<double>(bits);
    }

    /** Project the event onto the shared Wire model without loss.

        nil is null, str is text, bin is bytes and ext is an extension with
        its signed type in `subtype`. An integer keeps its sign as Wire's
        `negative` with `argument` equal to -1 - value. A float keeps its
        width and raw bits. A str, bin or ext fragment keeps `partial`, its
        total length in `count` and, in `argument`, the number of payload
        bytes delivered before it (zero for a whole value), which the typed
        mapping uses to assemble fragments. Positions, depth and offsets
        carry over.
        @return The generic event, borrowing the same payload.
    */
    [[nodiscard]] wire::event to_wire() const noexcept {
        wire::event e{};
        e.where = where;
        e.depth = depth;
        e.offset = offset;
        e.partial = partial;
        switch (kind) {
            case event_kind::nil: e.kind = wire::event_kind::null; break;
            case event_kind::boolean:
                e.kind = wire::event_kind::boolean;
                e.argument = bits;
                break;
            case event_kind::integer:
                e.kind = wire::event_kind::integer;
                e.negative = negative;
                e.argument = negative ? ~bits : bits;
                break;
            case event_kind::floating:
                e.kind = wire::event_kind::floating;
                e.width = width();
                e.argument = bits;
                e.number = number();
                break;
            case event_kind::str:
            case event_kind::bin:
            case event_kind::ext:
                if (kind == event_kind::str) {
                    e.kind = wire::event_kind::text;
                } else if (kind == event_kind::bin) {
                    e.kind = wire::event_kind::bytes;
                } else {
                    e.kind = wire::event_kind::extension;
                }
                // The extension type is signed: it widens with its sign.
                e.subtype = std::int64_t{ext_type};
                e.argument = fragment_offset;
                e.data = data;
                e.count = size;
                break;
            case event_kind::begin_array:
                e.kind = wire::event_kind::begin_array;
                e.count = size;
                break;
            case event_kind::end_array: e.kind = wire::event_kind::end_array; break;
            case event_kind::begin_map:
                e.kind = wire::event_kind::begin_map;
                e.count = size;
                break;
            case event_kind::end_map: e.kind = wire::event_kind::end_map; break;
        }
        return e;
    }

    /** Convert implicitly to the shared Wire event, so a cursor serves Wire algorithms.
        @return The same as to_wire().
    */
    // Implicit on purpose: wire::event_cursor reads current() as a wire::event.
    // NOLINTNEXTLINE(misc-explicit-constructor)
    operator wire::event() const noexcept { return to_wire(); }
};

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_EVENTS_HPP
