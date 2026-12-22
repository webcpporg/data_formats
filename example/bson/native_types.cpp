// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <span>
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using bytes = std::vector<std::byte>;

namespace {

// Native BSON types map to their own C++ types in records.
struct event_record {
    bson::object_id id;
    bson::utc_datetime at;
    bson::timestamp op;
    bson::decimal128 price;
    std::vector<std::byte> payload;
};
BOOST_DESCRIBE_STRUCT(event_record, (), (id, at, op, price, payload))

char const* name_of(bson::element_type t) {
    switch (t) {
        case bson::element_type::object_id: return "ObjectId";
        case bson::element_type::datetime: return "UTC datetime";
        case bson::element_type::timestamp: return "timestamp";
        case bson::element_type::decimal128: return "decimal128";
        case bson::element_type::regex: return "regex";
        case bson::element_type::binary: return "binary";
        case bson::element_type::javascript_with_scope: return "code with scope";
        case bson::element_type::min_key: return "min key";
        case bson::element_type::max_key: return "max key";
        case bson::element_type::int64: return "int64";
        case bson::element_type::null: return "null";
        default: return "other";
    }
}

}  // namespace

// MongoDB names a document's identifier "_id": BSON's own field name wins.
template <>
inline constexpr std::string_view
    webcpp::data_formats::bson::adapters::field_name<&event_record::id> = "_id";

int main() {
    // Write a document of native types with the push encoder.
    bytes out;
    bson::append_sink<bytes> sink(out);
    bson::encoder<bson::append_sink<bytes>> e(sink);
    bson::object_id id;
    for (std::size_t i = 0; i < id.bytes.size(); ++i) {
        id.bytes[i] = static_cast<std::byte>(0x60 + i);
    }
    bson::decimal128 price;  // 1.25 is 125 with exponent -2: coefficient 125, biased 6174.
    price.bytes[0] = std::byte{125};
    price.bytes[15] = std::byte{0x30};
    price.bytes[14] = std::byte{0x3c};
    bytes const uuid(16, std::byte{0xab});
    bool const ok = e.begin_document() && e.key("_id") && e.object_id(id) && e.key("at") &&
                    e.datetime(1700000000000) && e.key("op") &&
                    e.timestamp({.increment = 3, .seconds = 1700000000}) && e.key("price") &&
                    e.decimal128(price) && e.key("pattern") && e.regex("^a.*z$", "im") &&
                    e.key("uuid") && e.binary(uuid, bson::binary_subtype::uuid) &&
                    e.key("filter") && e.begin_code_with_scope("x > limit") && e.begin_document() &&
                    e.key("limit") && e.int64(10) && e.end_document() && e.end_code_with_scope() &&
                    e.key("low") && e.min_key() && e.key("high") && e.max_key() &&
                    e.key("missing") && e.null() && e.end_document();
    if (!ok || !e.done()) {
        return 1;
    }
    std::println("document of {} bytes", out.size());

    // Every element keeps its exact type and its exact bytes.
    auto doc = bson::parse_view(out);
    if (!doc) {
        return 2;
    }
    for (auto [key, value] : *doc->root().as_document()) {
        std::println("  {:8} {:16} {} bytes at offset {}", key, name_of(value.kind()),
                     value.encoded_bytes().size(), value.offset());
    }
    auto when = doc->root().at("at")->as_datetime();
    auto op = doc->root().at("op")->as_timestamp();
    auto regex = doc->root().at("pattern")->as_regex();
    auto code = doc->root().at("filter")->as_code_with_scope();
    std::println("at {} ms, op {}.{}, /{}/{}, code \"{}\" with {} scope variable", *when,
                 op->seconds, op->increment, regex->pattern, regex->options, code->code,
                 code->scope.size());

    // Copy through generic events: every native value arrives exactly.
    bytes copy;
    bson::append_sink<bytes> copy_sink(copy);
    bson::encoder<bson::append_sink<bytes>> copy_encoder(copy_sink);
    bson::adapters::event_writer<bson::append_sink<bytes>> writer{copy_encoder};
    bson::adapters::encoder_visitor<decltype(writer)> visitor{writer};
    boost::system::error_code ec;
    bson::wire_cursor cursor(out, ec);
    wire::drive(cursor, visitor, ec);
    std::println("generic copy: {}, identical {:d}", ec ? ec.message() : "ok", copy == out);

    // A record reads the native fields it describes and ignores the rest on request.
    event_record record;
    ec = webcpp::codecs::decode_into(bson::format(), out, record).error();
    std::println("record, closed: {}", ec.message());
    auto const only_result =
        webcpp::codecs::encode(bson::format(), event_record{
                                                   .id = id,
                                                   .at = {1700000000000},
                                                   .op = {.increment = 3, .seconds = 1700000000},
                                                   .price = price,
                                                   .payload = {},
                                               });
    if (!only_result) {
        return 1;
    }
    auto const& only = std::as_bytes(std::span(*only_result));
    ec = webcpp::codecs::decode_into(bson::format(), only, record).error();
    std::println("record, own bytes: {}, at {}, op {}, equal ids {:d}", ec ? ec.message() : "ok",
                 record.at.milliseconds, record.op.seconds, record.id == id);
}

// end::program[]
