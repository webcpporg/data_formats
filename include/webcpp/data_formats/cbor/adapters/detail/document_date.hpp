// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_DOCUMENT_DATE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_DOCUMENT_DATE_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <bit>
#include <chrono>
#include <limits>
#include <optional>
#include <string_view>
#include <webcpp/data_formats/cbor/detail/numeric.hpp>

namespace webcpp::data_formats::cbor::detail {
/** Exact UTC millisecond text in the initial four-digit-year mapping. */
inline std::optional<std::array<char, 24>> document_date_text(std::int64_t milliseconds) {
    using namespace std::chrono;
    const sys_time<std::chrono::milliseconds> instant{std::chrono::milliseconds{milliseconds}};
    // Check milliseconds before narrowing to days::rep or chrono::year.
    if (instant < sys_days{year{0} / January / 1} ||
        instant >= sys_days{year{10000} / January / 1}) {
        return {};
    }
    const auto day_point = floor<days>(instant);
    const year_month_day date{day_point};
    const hh_mm_ss time{instant - day_point};
    std::array<char, 24> text{};
    text[4] = '-';
    text[7] = '-';
    text[10] = 'T';
    text[13] = ':';
    text[16] = ':';
    text[19] = '.';
    text[23] = 'Z';
    const auto put = [&](std::size_t end, unsigned count, unsigned value) {
        while (count--) {
            text[--end] = static_cast<char>('0' + (value % 10));
            value /= 10;
        }
    };
    put(4, 4, static_cast<unsigned>(static_cast<int>(date.year())));
    put(7, 2, static_cast<unsigned>(date.month()));
    put(10, 2, static_cast<unsigned>(date.day()));
    put(13, 2, static_cast<unsigned>(time.hours().count()));
    put(16, 2, static_cast<unsigned>(time.minutes().count()));
    put(19, 2, static_cast<unsigned>(time.seconds().count()));
    put(23, 3, static_cast<unsigned>(time.subseconds().count()));
    return text;
}

/** Reads a bounded decimal component without accepting non-digits. */
inline std::optional<unsigned> document_date_number(std::string_view text, std::size_t begin,
                                                    std::size_t count) {
    if (begin > text.size() || count > text.size() - begin) {
        return {};
    }
    unsigned value = 0;
    for (std::size_t i = begin; i < begin + count; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return {};
        }
        value = (value * 10U) + static_cast<unsigned>(text[i] - '0');
    }
    return value;
}

/** Reads fractional seconds and rejects precision below one millisecond. */
inline std::optional<unsigned> document_date_fraction(std::string_view text,
                                                      std::size_t& position) {
    unsigned fractional = 0;
    unsigned count = 0;
    if (text[position] == '.') {
        ++position;
        while (position < text.size() && text[position] >= '0' && text[position] <= '9') {
            if (count < 3) {
                fractional = (fractional * 10U) + static_cast<unsigned>(text[position] - '0');
            } else if (text[position] != '0') {
                return {};
            }
            ++count;
            ++position;
        }
        if (count == 0) {
            return {};
        }
        while (count < 3) {
            fractional *= 10;
            ++count;
        }
    }
    return fractional;
}

/** Reads the complete timezone suffix as signed minutes east of UTC. */
inline std::optional<int> document_date_zone(std::string_view text, std::size_t position) {
    if (position == text.size()) {
        return {};
    }
    int zone_minutes = 0;
    if (text[position] == 'Z') {
        if (position + 1 != text.size()) {
            return {};
        }
    } else {
        if ((text[position] != '+' && text[position] != '-') || text.size() - position != 6 ||
            text[position + 3] != ':') {
            return {};
        }
        auto zh = document_date_number(text, position + 1, 2);
        auto zm = document_date_number(text, position + 4, 2);
        if (!zh || !zm || *zh > 23 || *zm > 59) {
            return {};
        }
        zone_minutes = static_cast<int>((*zh * 60U) + *zm) * (text[position] == '-' ? -1 : 1);
    }
    return zone_minutes;
}

/** Parses RFC 3339 with exact milliseconds, rejecting leap seconds and unsupported years. */
inline std::optional<std::int64_t> parse_document_date(std::string_view text) {
    using namespace std::chrono;
    if (text.size() < 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':') {
        return {};
    }
    auto yy = document_date_number(text, 0, 4);
    auto mo = document_date_number(text, 5, 2);
    auto dd = document_date_number(text, 8, 2);
    auto hh = document_date_number(text, 11, 2);
    auto mm = document_date_number(text, 14, 2);
    auto ss = document_date_number(text, 17, 2);
    if (!yy || !mo || !dd || !hh || !mm || !ss || *hh > 23 || *mm > 59 || *ss > 59) {
        return {};
    }
    const year_month_day date{year{static_cast<int>(*yy)}, month{*mo}, day{*dd}};
    if (!date.ok()) {
        return {};
    }
    std::size_t position = 19;
    const auto fractional = document_date_fraction(text, position);
    if (!fractional) {
        return {};
    }
    const auto zone_minutes = document_date_zone(text, position);
    if (!zone_minutes) {
        return {};
    }
    const auto value = duration_cast<milliseconds>(sys_days{date}.time_since_epoch()).count() +
                       (static_cast<std::int64_t>(*hh) * 3600000) +
                       (static_cast<std::int64_t>(*mm) * 60000) +
                       (static_cast<std::int64_t>(*ss) * 1000) + *fractional -
                       (static_cast<std::int64_t>(*zone_minutes) * 60000);
    // Offset normalization may cross the mapping's supported UTC-year boundary.
    if (!document_date_text(value)) {
        return {};
    }
    return value;
}

/** Encodes the exact rational milliseconds/1000 as binary64 when its denominator permits it. */
inline std::optional<float_bits> document_epoch_bits(std::int64_t milliseconds) {
    if (milliseconds % 125 != 0) {
        return {};
    }
    const auto signed_units = milliseconds / 125;
    const bool negative = signed_units < 0;
    auto units = negative ? static_cast<std::uint64_t>(-(signed_units + 1)) + 1
                          : static_cast<std::uint64_t>(signed_units);
    if (units == 0) {
        return float_bits{.width = float_width::binary64, .bits = 0};
    }
    int power = -3;
    while ((units & 1U) == 0) {
        units >>= 1U;
        ++power;
    }
    const auto width = std::bit_width(units);
    if (width > 53) {
        return {};
    }
    const auto exponent = width + static_cast<std::uint64_t>(power + 1022);
    const auto fraction = (units << (53U - width)) & 0xfffffffffffffULL;
    return float_bits{
        .width = float_width::binary64,
        .bits = (negative ? std::uint64_t{1} << 63U : 0) | (exponent << 52U) | fraction,
    };
}

/** Converts an IEEE epoch value to whole milliseconds using checked integer arithmetic. */
inline std::optional<std::int64_t> document_epoch_milliseconds(float_bits value) {
    const auto bits = binary64_bits(value);
    const auto exponent = static_cast<int>((bits >> 52U) & 0x7ffU);
    if (exponent == 0x7ff) {
        return {};
    }
    auto units = bits & 0xfffffffffffffULL;
    int power = exponent == 0 ? -1074 : exponent - 1075;
    if (exponent != 0) {
        units |= std::uint64_t{1} << 52U;
    }
    if (units == 0) {
        return 0;
    }
    while ((units & 1U) == 0) {
        units >>= 1U;
        ++power;
    }
    power += 3;
    if (power < 0 || power >= 64) {
        return {};
    }
    const bool negative = (bits >> 63U) != 0;
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    const auto limit = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()) +
                       (negative ? 1U : 0U);
    if (units > limit / 125U) {
        return {};
    }
    units *= 125;
    if (units > (limit >> static_cast<unsigned>(power))) {
        return {};
    }
    units <<= static_cast<unsigned>(power);
    if (negative) {
        return -static_cast<std::int64_t>(units - 1) - 1;
    }
    return static_cast<std::int64_t>(units);
}
}  // namespace webcpp::data_formats::cbor::detail
#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_DOCUMENT_DATE_HPP
