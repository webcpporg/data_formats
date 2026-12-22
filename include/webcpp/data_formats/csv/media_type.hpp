// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_MEDIA_TYPE_HPP
#define WEBCPP_DATA_FORMATS_CSV_MEDIA_TYPE_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>
#include <webcpp/data_formats/csv/options.hpp>

#include <boost/system/result.hpp>

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace webcpp::data_formats::csv {

namespace detail {

/** Compare ASCII text without regard to letter case. */
constexpr bool iequals(std::string_view a, std::string_view b) noexcept {
    auto const lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return std::ranges::equal(a, b, [&](char x, char y) { return lower(x) == lower(y); });
}

/** Whether a character is a token character of RFC 9110 (tchar). */
constexpr bool token_char(char c) noexcept {
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
        return true;
    }
    return std::string_view("!#$%&'*+-.^_`|~").contains(c);
}

/** Remove spaces and horizontal tabs at both ends. */
constexpr std::string_view trim(std::string_view s) noexcept {
    while (s.starts_with(' ') || s.starts_with('\t')) {
        s.remove_prefix(1);
    }
    while (s.ends_with(' ') || s.ends_with('\t')) {
        s.remove_suffix(1);
    }
    return s;
}

/** Whether a token is nonempty and made of token characters. */
constexpr bool is_token(std::string_view s) noexcept {
    return !s.empty() && std::ranges::all_of(s, token_char);
}

/** Take a prefix of n characters from s. */
constexpr std::string_view take(std::string_view& s, std::size_t n) noexcept {
    std::string_view const head(s.data(), n < s.size() ? n : s.size());
    s.remove_prefix(head.size());
    return head;
}

/** Read one `name=value` parameter: a token name, then a token or a quoted
    string without escapes (both values the registration names are tokens). */
constexpr bool parameter(std::string_view& rest, std::string_view& name,
                         std::string_view& value) noexcept {
    name = take(rest, rest.find('='));
    if (!is_token(name) || !rest.starts_with('=')) {
        return false;
    }
    rest.remove_prefix(1);
    if (!rest.starts_with('"')) {
        value = take(rest, rest.find_first_of("; \t"));
        return is_token(value);
    }
    rest.remove_prefix(1);
    value = take(rest, rest.find('"'));
    if (!rest.starts_with('"') || value.contains('\\')) {
        return false;
    }
    rest.remove_prefix(1);
    return true;
}

/** Apply one parameter to a dialect.
    @param name Parameter name.
    @param value Parameter value.
    @param d Dialect to update.
    @param seen Bit 0 for header, bit 1 for charset, to refuse repeated parameters.
    @return success, invalid_media_type or unsupported_charset.
*/
constexpr errc apply(std::string_view name, std::string_view value, dialect& d,
                     unsigned& seen) noexcept {
    if (iequals(name, "header")) {
        if ((seen & 1U) != 0 || (value != "present" && value != "absent")) {
            return errc::invalid_media_type;
        }
        seen |= 1U;
        d.header = value == "present" ? header_row::present : header_row::absent;
        return errc::success;
    }
    if (iequals(name, "charset")) {
        if ((seen & 2U) != 0) {
            return errc::invalid_media_type;
        }
        seen |= 2U;
        return iequals(value, "utf-8") || iequals(value, "us-ascii") ? errc::success
                                                                     : errc::unsupported_charset;
    }
    return errc::invalid_media_type;
}

}  // namespace detail

/** Select the dialect a text/csv media type describes.

    The input is a complete media type, for example
    `text/csv; charset=utf-8; header=present`. The type and subtype must be
    `text/csv`, compared without regard to case; parameters follow RFC 9110
    syntax (token names, token or quoted-string values, optional spaces
    around semicolons, empty parameters allowed). `header` selects
    header_row::present or header_row::absent and must be exactly `present`
    or `absent`; without it the base dialect's choice stays. `charset` may
    be `utf-8` or `us-ascii`, in any case: US-ASCII is a subset of UTF-8 and
    the default is UTF-8. Any other charset is unsupported_charset, because
    the library never transcodes. Any other parameter, a repeated parameter
    or a syntax error is invalid_media_type.
    @param media_type The media type with its parameters.
    @param base The dialect whose other choices are kept.
    @return The dialect, or invalid_media_type or unsupported_charset.
*/
[[nodiscard]] inline boost::system::result<dialect> dialect_of_media_type(
    std::string_view media_type, dialect base = {}) noexcept {
    auto rest = media_type;
    if (!detail::iequals(detail::trim(detail::take(rest, rest.find(';'))), "text/csv")) {
        return make_error_code(errc::invalid_media_type);
    }
    unsigned seen = 0;
    while (true) {
        rest = detail::trim(rest);
        if (rest.empty()) {
            return base;
        }
        if (rest.starts_with(';')) {
            rest.remove_prefix(1);
            continue;
        }
        std::string_view name;
        std::string_view value;
        if (!detail::parameter(rest, name, value)) {
            return make_error_code(errc::invalid_media_type);
        }
        if (auto const e = detail::apply(name, value, base, seen); e != errc::success) {
            return make_error_code(e);
        }
        rest = detail::trim(rest);
        if (!rest.empty() && !rest.starts_with(';')) {
            return make_error_code(errc::invalid_media_type);
        }
    }
}

/** The media type of what a dialect reads.

    The registration has a parameter for the header only; a dialect with
    another delimiter or quote is a private agreement the media type cannot
    state.
    @param d Dialect.
    @return `text/csv; charset=utf-8; header=present` or `text/csv; charset=utf-8; header=absent`.
*/
[[nodiscard]] constexpr std::string_view media_type_of(dialect const& d) noexcept {
    return d.header == header_row::present ? "text/csv; charset=utf-8; header=present"
                                           : "text/csv; charset=utf-8; header=absent";
}

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_MEDIA_TYPE_HPP
