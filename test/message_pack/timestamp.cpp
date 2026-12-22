// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The timestamp helpers: the three layouts, the nanosecond check, the
// floor semantics of negative instants and checked conversions to and from
// nanosecond time points.

#include "support/common.hpp"

#include <boost/core/lightweight_test.hpp>

#include <chrono>
#include <cstdint>
#include <limits>

namespace {

using namespace test;
using ns = std::chrono::nanoseconds;
using point = std::chrono::sys_time<ns>;

std::string encoded(mp::timestamp t) {
    auto const r = mp::encode_timestamp(t);
    if (!r) {
        return "error:" + r.error().message();
    }
    return hex_of(r->data());
}

void layouts() {
    BOOST_TEST_EQ(encoded({0, 0}), "00000000");
    BOOST_TEST_EQ(encoded({4294967295, 0}), "ffffffff");
    BOOST_TEST_EQ(encoded({4294967296, 0}), "0000000100000000");
    BOOST_TEST_EQ(encoded({0, 1}), "0000000400000000");
    BOOST_TEST_EQ(encoded({17179869183, 999999999}), "ee6b27ffffffffff");
    BOOST_TEST_EQ(encoded({17179869184, 0}), "000000000000000400000000");
    BOOST_TEST_EQ(encoded({-1, 500000000}), "1dcd6500ffffffffffffffff");
    BOOST_TEST_EQ(encoded({0, 1000000000}), "error:invalid_timestamp");
    BOOST_TEST_EQ(encoded({-1, 4294967295u}), "error:invalid_timestamp");
    // Every instant decodes back from its encoding.
    for (mp::timestamp const t : {
             mp::timestamp{.seconds = 0, .nanoseconds = 0},
             mp::timestamp{.seconds = 1, .nanoseconds = 1},
             mp::timestamp{.seconds = -1, .nanoseconds = 0},
             mp::timestamp{.seconds = INT64_MIN, .nanoseconds = 0},
             mp::timestamp{.seconds = INT64_MAX, .nanoseconds = 999999999},
             mp::timestamp{.seconds = 17179869183, .nanoseconds = 5},
             mp::timestamp{.seconds = -2208988801, .nanoseconds = 999999999},
         }) {
        auto const data = mp::encode_timestamp(t);
        auto const back = mp::decode_timestamp(data->data());
        BOOST_TEST(back.has_value() && *back == t);
    }
    // Decoding checks the length and the nanoseconds of the 64 and 96-bit layouts.
    auto const bad64 = hex("ee 6b 28 00 00 00 00 00");
    BOOST_TEST(mp::decode_timestamp(bad64).error() == mp::errc::invalid_timestamp);
    auto const bad96 = hex("3b 9a ca 00 00 00 00 00 00 00 00 00");
    BOOST_TEST(mp::decode_timestamp(bad96).error() == mp::errc::invalid_timestamp);
    auto const odd = hex("00 00 00");
    BOOST_TEST(mp::decode_timestamp(odd).error() == mp::errc::invalid_timestamp);
    // Ordering is chronological.
    BOOST_TEST((mp::timestamp{-1, 999999999} < mp::timestamp{0, 0}));
    static_assert(mp::encode_timestamp({.seconds = 1, .nanoseconds = 0})->size == 4);
}

void time_points() {
    BOOST_TEST(*mp::to_sys_time({0, 0}) == point(ns(0)));
    BOOST_TEST(*mp::to_sys_time({-1, 500000000}) == point(ns(-500000000)));
    BOOST_TEST(*mp::to_sys_time({-1, 999999999}) == point(ns(-1)));
    BOOST_TEST(mp::from_sys_time(point(ns(-1))) == (mp::timestamp{-1, 999999999}));
    BOOST_TEST(mp::from_sys_time(point(ns(-1500000000))) == (mp::timestamp{-2, 500000000}));
    BOOST_TEST(mp::from_sys_time(point(ns(1500000000))) == (mp::timestamp{1, 500000000}));
    // The extremes of a signed 64-bit nanosecond count, exactly.
    // The parentheses keep <windows.h>'s max and min macros from expanding.
    // NOLINTBEGIN(readability-redundant-parentheses)
    auto const most = (std::numeric_limits<std::int64_t>::max)();
    auto const least = (std::numeric_limits<std::int64_t>::min)();
    // NOLINTEND(readability-redundant-parentheses)
    auto const top = mp::from_sys_time(point(ns(most)));
    auto const bottom = mp::from_sys_time(point(ns(least)));
    BOOST_TEST(*mp::to_sys_time(top) == point(ns(most)));
    BOOST_TEST(*mp::to_sys_time(bottom) == point(ns(least)));
    BOOST_TEST((bottom == mp::timestamp{-9223372037, 145224192}));
    BOOST_TEST(mp::to_sys_time({top.seconds, top.nanoseconds + 1}).error() ==
               mp::errc::integer_overflow);
    BOOST_TEST(mp::to_sys_time({bottom.seconds, bottom.nanoseconds - 1}).error() ==
               mp::errc::integer_overflow);
    BOOST_TEST(mp::to_sys_time({INT64_MAX, 0}).error() == mp::errc::integer_overflow);
    BOOST_TEST(mp::to_sys_time({INT64_MIN, 0}).error() == mp::errc::integer_overflow);
    BOOST_TEST(mp::to_sys_time({0, 1000000000}).error() == mp::errc::invalid_timestamp);
}

}  // namespace

int main() {
    layouts();
    time_points();
    return boost::report_errors();
}
