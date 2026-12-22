// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Same application for every target. Runtime input keeps both operations live.
#ifdef WEBCPP_BENCH_bencode
#include <webcpp/data_formats/bencode/codecs.hpp>
constexpr auto format = webcpp::data_formats::bencode::format{};
#elifdef WEBCPP_BENCH_bson
#include <webcpp/data_formats/bson/codecs.hpp>
constexpr auto format = webcpp::data_formats::bson::format{};
#elifdef WEBCPP_BENCH_cbor
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
constexpr auto format = webcpp::data_formats::cbor::format{};
#elifdef WEBCPP_BENCH_csv
#include <webcpp/data_formats/csv/codecs.hpp>
constexpr auto format = webcpp::data_formats::csv::format{};
#elifdef WEBCPP_BENCH_message_pack
#include <webcpp/data_formats/message_pack/codecs.hpp>
constexpr auto format = webcpp::data_formats::message_pack::formats::message_pack;
#elifdef WEBCPP_BENCH_ubjson
#include <webcpp/data_formats/ubjson/codecs.hpp>
constexpr auto format = webcpp::data_formats::ubjson::format{};
#else
#error "Choose one data format"
#endif

#include <boost/describe.hpp>

#include <cstdint>
#include <string>

namespace {
struct item {
    std::string name;
    std::uint64_t size{};
    bool operator==(item const&) const = default;
};
BOOST_DESCRIBE_STRUCT(item, (), (name, size))
}  // namespace

// Keep the standard main signature. Allocation failure invalidates this probe.
// NOLINTNEXTLINE(bugprone-exception-escape,misc-const-correctness)
int main(int argc, char** argv) {
    item const source{.name = argc > 1 ? argv[1] : "demo", .size = 42};
    auto const encoded = webcpp::codecs::encode(format, source);
    if (!encoded) {
        return 1;
    }
    item destination;
    auto const result = webcpp::codecs::decode_into(format, *encoded, destination);
    return result && destination == source ? 0 : 2;
}
