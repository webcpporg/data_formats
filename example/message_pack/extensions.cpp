// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <span>
#include <webcpp/data_formats/message_pack/codecs.hpp>

#include <webcpp/data_formats/message_pack.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <print>
#include <vector>

namespace mp = webcpp::data_formats::message_pack;

namespace {

void print_hex(mp::byte_view bytes) {
    for (auto const b : bytes) {
        std::print("{:02x}", std::to_integer<unsigned>(b));
    }
    std::println("");
}

// tag::typed[]
struct event_log {
    std::string what;
    mp::timestamp at;
};
BOOST_DESCRIBE_STRUCT(event_log, (), (what, at))
// end::typed[]

}  // namespace

int main() {
    // tag::write[]
    // An application extension of type 1 and three timestamps, each in its smallest layout,
    // the last half a second before the epoch.
    std::vector<std::byte> out;
    mp::encoder writer(mp::append_sink<std::vector<std::byte>>(out), mp::encode_options{});
    std::array const point{std::byte{0x0a}, std::byte{0x14}};
    writer.begin_array(4);
    writer.ext(1, point);
    writer.timestamp({.seconds = 1514862245, .nanoseconds = 0});          // 32-bit layout
    writer.timestamp({.seconds = 1514862245, .nanoseconds = 678901234});  // 64-bit layout
    writer.timestamp({.seconds = -1, .nanoseconds = 500000000});          // 96-bit layout
    writer.end_array();
    if (!writer.finish()) {
        return 1;
    }
    print_hex(out);
    // end::write[]

    // tag::read[]
    // Views expose the signed type and the exact payload of every extension.
    auto const document = mp::parse_view(out);
    if (!document) {
        return 2;
    }
    mp::timestamp last{};
    for (auto const value : document->root().as_array().value()) {
        auto const ext = value.as_ext().value();
        std::print("type {}, {} data bytes", ext.type, ext.data.size());
        if (auto const t = value.as_timestamp()) {
            std::print(": {} s, {} ns", static_cast<long long>(t->seconds), t->nanoseconds);
            last = *t;
        }
        std::println("");
    }
    // Checked conversion to a nanosecond time point of the civil calendar.
    if (auto const instant = mp::to_sys_time(last)) {
        std::println("last: {} ns from the epoch",
                     static_cast<long long>(instant->time_since_epoch().count()));
    }
    // end::read[]

    // tag::invalid[]
    // A type -1 extension must be a valid timestamp: here nanoseconds reach one billion.
    std::array const bad{
        std::byte{0xd7}, std::byte{0xff}, std::byte{0xee}, std::byte{0x6b}, std::byte{0x28},
        std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00},
    };
    auto const refused = mp::parse_view(mp::byte_view(bad));
    std::println("validated: {} at offset {}", refused.error().code.message(),
                 refused.error().offset);
    mp::parse_options opaque{};
    opaque.timestamps = mp::timestamp_policy::opaque;
    auto const kept = mp::parse_view(mp::byte_view(bad), opaque);
    std::println("opaque: {} data bytes kept", kept->root().payload().size());
    // end::invalid[]

    // tag::mapping[]
    // A typed timestamp leaf maps to the extension.
    boost::system::error_code ec;
    auto const bytes_result = webcpp::codecs::encode(
        mp::formats::message_pack_t(),
        event_log{.what = "boot", .at = {.seconds = 1700000000, .nanoseconds = 5}});
    if (!bytes_result) {
        return 1;
    }
    auto const& bytes = std::as_bytes(std::span(*bytes_result));
    print_hex(bytes);
    event_log back;
    ec = webcpp::codecs::decode_into(mp::formats::message_pack_t(), mp::byte_view(bytes), back)
             .error();
    std::println("{} at {} s + {} ns", back.what, static_cast<long long>(back.at.seconds),
                 back.at.nanoseconds);
    // end::mapping[]
    return ec ? 3 : 0;
}

// end::program[]
