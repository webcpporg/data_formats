// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_DETAIL_INTEGER_PROJECTION_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_DETAIL_INTEGER_PROJECTION_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <algorithm>
#include <array>
#include <boost/charconv/from_chars.hpp>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <webcpp/data_formats/bencode/events.hpp>

namespace webcpp::data_formats::bencode::detail {
namespace be = webcpp::data_formats::bencode;
/** Error channel shared by all named callbacks. */
using boost::system::error_code;
/** Borrowed fragment of the decimal spelling. */
using text = std::string_view;

/** Dispatch the exact decimal and any representable machine integer. */
template <class Handler>
struct integer_projection {
    /** Receiver of partial and final numeric callbacks. */
    Handler& h;
    /** Scratch storage for a machine-size decimal split between writes. */
    std::array<char, 20> number{};  // Enough for INT64_MIN and UINT64_MAX.

    /** Select the signed, unsigned or arbitrary-precision completion callback. */
    bool complete(text last, std::size_t n, error_code& ec) {
        if (n <= number.size()) {
            auto const* const first = last.size() == n ? last.data() : number.data();
            auto const* const end = first + n;
            if (first[0] == '-') {
                std::int64_t v{};
                auto const r = boost::charconv::from_chars(first, end, v);
                if (r.ec == std::errc{} && r.ptr == end) {
                    return h.on_int64(v, last, n, ec);
                }
            } else {
                std::uint64_t v{};
                auto const r = boost::charconv::from_chars(first, end, v);
                if (r.ec == std::errc{} && r.ptr == end) {
                    // Both sides unsigned: MSVC rejects a mixed comparison (C4018).
                    if (v <= std::uint64_t{INT64_MAX}) {
                        return h.on_int64(static_cast<std::int64_t>(v), last, n, ec);
                    }
                    return h.on_uint64(v, last, n, ec);
                }
            }
        }
        return h.on_big_integer(last, n, ec);
    }

    /** Deliver one bounded integer fragment and account for a possible sign. */
    be::result<be::flow> operator()(be::event const& e) {
        using enum be::event_kind;
        error_code ec;
        if (e.type == integer_begin) {
            return be::flow::next;
        }
        auto const final = e.type == integer_end;
        auto const part = be::as_text(e.data);
        auto const n = e.end - e.payload - (final ? 1u : 0u);
        if (n <= number.size() && (!final || part.size() != n) && !part.empty()) {
            std::ranges::copy(part, number.data() + (n - part.size()));
        }
        auto const ok = final ? complete(part, n, ec) : h.on_integer_part(part, n, ec);
        if (!ok || ec) {
            auto d = be::fail(be::errc::handler_error, e.begin, be::stage::handler);
            d.cause = ec;
            return d;
        }
        return be::flow::next;
    }
};

}  // namespace webcpp::data_formats::bencode::detail
#endif
