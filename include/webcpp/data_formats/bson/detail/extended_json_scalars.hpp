// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_DETAIL_EXTENDED_JSON_SCALARS_HPP
#define WEBCPP_DATA_FORMATS_BSON_DETAIL_EXTENDED_JSON_SCALARS_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/codecs/hex.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/charconv/from_chars.hpp>
#include <boost/json/value.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace webcpp::data_formats::bson::adapters::detail::extjson {

/** Borrow an object member only if its value is a string. */
[[nodiscard]] inline std::optional<std::string_view> text_field(boost::json::object const& object,
                                                                std::string_view key) noexcept {
    auto const* v = object.if_contains(key);
    if (v == nullptr || !v->is_string()) {
        return {};
    }
    auto const& s = v->get_string();
    return std::string_view(s.data(), s.size());
}

/** Read one complete numeric token of the requested type. */
template <class T>
[[nodiscard]] std::optional<T> number(std::string_view text) noexcept {
    if (text.empty()) {
        return {};
    }
    T value{};
    auto const r = boost::charconv::from_chars(text.data(), text.data() + text.size(), value);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) {
        return {};
    }
    return value;
}

/** Read a finite double or a canonical special value. */
[[nodiscard]] inline std::optional<double> real(std::string_view text) noexcept {
    if (text == "NaN") {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (text == "Infinity") {
        return std::numeric_limits<double>::infinity();
    }
    if (text == "-Infinity") {
        return -std::numeric_limits<double>::infinity();
    }
    auto const parsed = number<double>(text);
    if (!parsed || !std::isfinite(*parsed)) {
        return {};
    }
    return parsed;
}

/** Read a timestamp component in the unsigned 32-bit range. */
[[nodiscard]] inline std::optional<std::uint32_t> timestamp_part(boost::json::object const& object,
                                                                 std::string_view key) noexcept {
    auto const* v = object.if_contains(key);
    if (v == nullptr || !v->is_int64() || !std::in_range<std::uint32_t>(v->get_int64())) {
        return {};
    }
    return static_cast<std::uint32_t>(v->get_int64());
}

/** Decode the twelve bytes of a hexadecimal ObjectId. */
[[nodiscard]] inline std::optional<object_id> oid(std::string_view text) {
    using octets = std::array<std::uint8_t, 12>;
    auto const raw = codecs::decode<octets>(codecs::formats::hex, text);
    if (!raw) {
        return {};
    }
    object_id id;
    std::ranges::transform(*raw, id.bytes.begin(),
                           [](std::uint8_t v) { return static_cast<std::byte>(v); });
    return id;
}

/** Decode a hyphenated UUID in canonical byte order. */
[[nodiscard]] inline std::optional<std::array<std::uint8_t, 16>> uuid(std::string_view text) {
    if (text.size() != 36) {
        return {};
    }
    std::array<char, 32> compact{};
    std::size_t n = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != '-') {
                return {};
            }
        } else {
            compact[n++] = text[i];
        }
    }
    using octets = std::array<std::uint8_t, 16>;
    auto const raw = codecs::decode<octets>(codecs::formats::hex, compact);
    if (!raw) {
        return {};
    }
    return *raw;
}

/** Read a UTC designator or a signed offset in minutes. */
[[nodiscard]] inline std::optional<int> zone_minutes(std::string_view zone) {
    if (zone == "Z") {
        return 0;
    }
    if (zone.size() != 6 || (zone[0] != '+' && zone[0] != '-') || zone[3] != ':') {
        return {};
    }
    auto const h = number<unsigned>(zone.substr(1, 2));
    auto const m = number<unsigned>(zone.substr(4, 2));
    if (!h || !m || *h > 23 || *m > 59) {
        return {};
    }
    return static_cast<int>((*h * 60) + *m) * (zone[0] == '-' ? -1 : 1);
}

// The relaxed form has an explicit UTC designator or numeric offset and
// up to three fractional digits. Parse only exact milliseconds.
/** Convert a checked calendar date and zone to exact Unix milliseconds. */
[[nodiscard]] inline std::optional<std::int64_t> iso_date(std::string_view s) {
    if (s.size() < 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' ||
        s[16] != ':') {
        return {};
    }
    auto const y = number<unsigned>(s.substr(0, 4));
    auto const m = number<unsigned>(s.substr(5, 2));
    auto const d = number<unsigned>(s.substr(8, 2));
    auto const hour = number<unsigned>(s.substr(11, 2));
    auto const minute = number<unsigned>(s.substr(14, 2));
    auto const second = number<unsigned>(s.substr(17, 2));
    if (!y || !m || !d || !hour || !minute || !second || *hour > 23 || *minute > 59 ||
        *second > 59) {
        return {};
    }
    std::chrono::year_month_day const day{std::chrono::year{static_cast<int>(*y)},
                                          std::chrono::month{*m}, std::chrono::day{*d}};
    if (!day.ok()) {
        return {};
    }
    s.remove_prefix(19);
    unsigned millis = 0;
    if (s.starts_with('.')) {
        s.remove_prefix(1);
        auto const n = s.find_first_not_of("0123456789");
        if (n == 0 || n > 3) {
            return {};
        }
        constexpr auto scales = std::to_array<unsigned>({100, 10, 1});
        for (std::size_t i = 0; i < n; ++i) {
            millis += static_cast<unsigned>(s[i] - '0') * scales[i];
        }
        s.remove_prefix(n);
    }
    auto const zone = zone_minutes(s);
    if (!zone) {
        return {};
    }
    auto const instant = std::chrono::sys_days(day) + std::chrono::hours{*hour} +
                         std::chrono::minutes{*minute} + std::chrono::seconds{*second} +
                         std::chrono::milliseconds{millis} - std::chrono::minutes{*zone};
    return instant.time_since_epoch().count();
}

/** Read a canonical or relaxed Extended JSON date. */
[[nodiscard]] inline std::optional<std::int64_t> date(boost::json::value const& v) {
    if (auto const* s = v.if_string()) {
        return iso_date({s->data(), s->size()});
    }
    if (auto const* obj = v.if_object(); obj != nullptr && obj->size() == 1) {
        if (auto const text = text_field(*obj, "$numberLong")) {
            return number<std::int64_t>(*text);
        }
    }
    return {};
}

}  // namespace webcpp::data_formats::bson::adapters::detail::extjson

#endif  // WEBCPP_DATA_FORMATS_BSON_DETAIL_EXTENDED_JSON_SCALARS_HPP
