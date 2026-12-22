// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_TIMESTAMP_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_TIMESTAMP_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <boost/system/result.hpp>

#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace webcpp::data_formats::message_pack {

/** An instant of the predefined timestamp extension (type -1).

    The instant is `seconds + nanoseconds / 1e9` after 1970-01-01T00:00:00Z,
    with nanoseconds from 0 to 999999999, so a negative fraction of a second
    is written with the next lower second: -0.5 s is {-1, 500000000}. This
    is the range of the 96-bit layout, from -(2^63) to 2^63 seconds.
*/
struct timestamp {
    /** Whole seconds since the epoch, floor of the instant. */
    std::int64_t seconds{};
    /** Nanoseconds after the second, below one billion. */
    std::uint32_t nanoseconds{};

    /** Compare two instants field by field.
        @return True when both fields are equal.
    */
    friend constexpr bool operator==(timestamp, timestamp) = default;

    /** Order two instants chronologically.
        @return The order of seconds, then of nanoseconds.
    */
    friend constexpr auto operator<=>(timestamp, timestamp) = default;
};

/** Nanoseconds in one second; the exclusive bound of timestamp::nanoseconds. */
inline constexpr std::uint32_t nanoseconds_per_second = 1000000000;

/** The data bytes of a timestamp extension, without marker and type. */
struct timestamp_payload {
    /** Big-endian layout; the first `size` bytes are used. */
    std::array<std::byte, 12> bytes{};
    /** 4, 8 or 12. */
    std::size_t size{};

    /** Borrow the used bytes.
        @return A view of the first size bytes.
    */
    [[nodiscard]] byte_view data() const noexcept { return byte_view(bytes).first(size); }
};

/** Decode the data of a timestamp extension.

    The layout follows the length: 4 bytes are unsigned seconds, 8 bytes
    hold 30 bits of nanoseconds above 34 bits of unsigned seconds, and 12
    bytes hold unsigned 32-bit nanoseconds then signed 64-bit seconds.
    Non-minimal layouts are accepted.
    @param data Extension data, without marker, length or type.
    @return The instant, or invalid_timestamp for another length or for
    nanoseconds above 999999999.
*/
[[nodiscard]] constexpr boost::system::result<timestamp> decode_timestamp(byte_view data) noexcept {
    switch (data.size()) {
        case 4:
            return timestamp{
                .seconds = static_cast<std::int64_t>(detail::load_be(data.data(), 4)),
                .nanoseconds = 0,
            };
        case 8: {
            auto const word = detail::load_be(data.data(), 8);
            auto const nanoseconds = static_cast<std::uint32_t>(word >> 34u);
            if (nanoseconds >= nanoseconds_per_second) {
                return make_error_code(errc::invalid_timestamp);
            }
            return timestamp{
                .seconds = static_cast<std::int64_t>(word & 0x3ffffffffULL),
                .nanoseconds = nanoseconds,
            };
        }
        case 12: {
            auto const nanoseconds = static_cast<std::uint32_t>(detail::load_be(data.data(), 4));
            if (nanoseconds >= nanoseconds_per_second) {
                return make_error_code(errc::invalid_timestamp);
            }
            auto const bits = detail::load_be(data.data() + 4, 8);
            return timestamp{
                .seconds = static_cast<std::int64_t>(bits),
                .nanoseconds = nanoseconds,
            };
        }
        default: return make_error_code(errc::invalid_timestamp);
    }
}

/** Encode an instant in the smallest layout that holds it.

    Seconds from 0 to 2^32-1 without nanoseconds use 4 bytes; seconds from
    0 to 2^34-1 use 8 bytes; every other instant uses 12 bytes.
    @param t Instant to encode.
    @return The data bytes, or invalid_timestamp for nanoseconds above 999999999.
*/
[[nodiscard]] constexpr boost::system::result<timestamp_payload> encode_timestamp(
    timestamp t) noexcept {
    if (t.nanoseconds >= nanoseconds_per_second) {
        return make_error_code(errc::invalid_timestamp);
    }
    timestamp_payload out{};
    if (t.seconds >= 0 && (static_cast<std::uint64_t>(t.seconds) >> 34u) == 0) {
        auto const word = (static_cast<std::uint64_t>(t.nanoseconds) << 34u) |
                          static_cast<std::uint64_t>(t.seconds);
        if ((word & 0xffffffff00000000ULL) == 0) {
            detail::store_be(out.bytes.data(), word, 4);
            out.size = 4;
        } else {
            detail::store_be(out.bytes.data(), word, 8);
            out.size = 8;
        }
        return out;
    }
    detail::store_be(out.bytes.data(), t.nanoseconds, 4);
    detail::store_be(out.bytes.data() + 4, static_cast<std::uint64_t>(t.seconds), 8);
    out.size = 12;
    return out;
}

/** Convert an instant to a nanosecond time point of the civil calendar.
    @param t Instant with nanoseconds below one billion.
    @return The time point, invalid_timestamp for out-of-range nanoseconds,
    or integer_overflow when the instant is outside the signed 64-bit
    nanosecond range (about the years 1677 to 2262).
*/
[[nodiscard]] constexpr boost::system::result<std::chrono::sys_time<std::chrono::nanoseconds>>
to_sys_time(timestamp t) noexcept {
    if (t.nanoseconds >= nanoseconds_per_second) {
        return make_error_code(errc::invalid_timestamp);
    }
    constexpr std::int64_t billion = nanoseconds_per_second;
    // The parentheses keep <windows.h>'s max and min macros from expanding.
    // NOLINTBEGIN(readability-redundant-parentheses)
    constexpr auto most = (std::numeric_limits<std::int64_t>::max)();
    constexpr auto least = (std::numeric_limits<std::int64_t>::min)();
    // NOLINTEND(readability-redundant-parentheses)
    std::int64_t count = 0;
    if (t.seconds >= 0) {
        if (t.seconds > (most - t.nanoseconds) / billion) {
            return make_error_code(errc::integer_overflow);
        }
        count = (t.seconds * billion) + static_cast<std::int64_t>(t.nanoseconds);
    } else {
        // (seconds + 1) * 1e9 - (1e9 - nanoseconds), each step checked.
        if (t.seconds + 1 < least / billion) {
            return make_error_code(errc::integer_overflow);
        }
        auto const whole = (t.seconds + 1) * billion;
        auto const back = billion - static_cast<std::int64_t>(t.nanoseconds);
        if (whole < least + back) {
            return make_error_code(errc::integer_overflow);
        }
        count = whole - back;
    }
    return std::chrono::sys_time<std::chrono::nanoseconds>(std::chrono::nanoseconds(count));
}

/** Convert a nanosecond time point to an instant, flooring negative fractions.
    @param point Time point of the civil calendar.
    @return The instant; -1 ns becomes {-1, 999999999}.
*/
[[nodiscard]] constexpr timestamp from_sys_time(
    std::chrono::sys_time<std::chrono::nanoseconds> point) noexcept {
    constexpr std::int64_t billion = nanoseconds_per_second;
    auto const count = point.time_since_epoch().count();
    auto seconds = count / billion;
    auto remainder = count % billion;
    if (remainder < 0) {
        remainder += billion;
        --seconds;
    }
    return {.seconds = seconds, .nanoseconds = static_cast<std::uint32_t>(remainder)};
}

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_TIMESTAMP_HPP
