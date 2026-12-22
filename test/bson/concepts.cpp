// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Compile-time contracts of the Wire binding: which C++ types are BSON
// sources and destinations, which are whole documents, and which are
// excluded because BSON has no exact representation for them; the typed
// operations accept exactly the document types and refuse character arrays.

#include <webcpp/data_formats/bson/codecs.hpp>
#include "../support/result.hpp"

#include "model.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/describe.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace adapters = bson::adapters;

namespace {

namespace shapes {

/** Every leaf the binding maps exactly. */
struct leaves {
    bool flag;
    std::int8_t i8;
    std::int32_t i32;
    std::int64_t i64;
    std::uint32_t u32;
    std::uint64_t u64;
    double number;
    std::string text;
    std::vector<std::byte> blob;
    bson::object_id id;
    bson::decimal128 amount;
    bson::timestamp stamp;
    bson::utc_datetime when;
};
BOOST_DESCRIBE_STRUCT(leaves, (),
                      (flag, i8, i32, i64, u32, u64, number, text, blob, id, amount, stamp, when))

/** Records holding one field of a type BSON cannot represent exactly. */
struct char_field {
    char value;
};
BOOST_DESCRIBE_STRUCT(char_field, (), (value))

struct wchar_field {
    wchar_t value;
};
BOOST_DESCRIBE_STRUCT(wchar_field, (), (value))

struct char8_field {
    char8_t value;
};
BOOST_DESCRIBE_STRUCT(char8_field, (), (value))

struct char16_field {
    char16_t value;
};
BOOST_DESCRIBE_STRUCT(char16_field, (), (value))

struct char32_field {
    char32_t value;
};
BOOST_DESCRIBE_STRUCT(char32_field, (), (value))

struct chars_field {
    std::vector<char> value;
};
BOOST_DESCRIBE_STRUCT(chars_field, (), (value))

struct float_field {
    float value;
};
BOOST_DESCRIBE_STRUCT(float_field, (), (value))

struct invalid_key {
    int value{};
};
BOOST_DESCRIBE_STRUCT(invalid_key, (), (value))

struct null_key {
    int value{};
};
BOOST_DESCRIBE_STRUCT(null_key, (), (value))

}  // namespace shapes

}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&shapes::invalid_key::value> =
    "\xf4\x90\x80\x80";
template <>
inline constexpr std::string_view
    webcpp::data_formats::bson::adapters::field_name<&shapes::null_key::value> =
        std::string_view("a\0b", 3);

static_assert(!adapters::document_source<shapes::invalid_key>);
static_assert(!adapters::document_destination<shapes::invalid_key>);
static_assert(!adapters::document_source<shapes::null_key>);
static_assert(!adapters::document_destination<shapes::null_key>);

template <class T>
concept resettable =
    requires(webcpp::wire::basic_serializer<bson::detail::serializer_format>& writer,
             T const* source) { writer.reset(source); };
static_assert(resettable<model::manifest>);
static_assert(resettable<std::map<std::string, std::int32_t>>);
static_assert(!resettable<std::vector<model::file_entry>>);
static_assert(!resettable<std::int32_t>);

// The shared model and the leaves are documents both ways.
static_assert(adapters::document_source<model::file_entry>);
static_assert(adapters::document_destination<model::file_entry>);
static_assert(adapters::document_source<model::manifest>);
static_assert(adapters::document_destination<model::manifest>);
static_assert(adapters::document_source<shapes::leaves>);
static_assert(adapters::document_destination<shapes::leaves>);
static_assert(adapters::document_source<std::map<std::string, std::int32_t>>);
static_assert(adapters::document_destination<std::unordered_map<std::string, std::string>>);

// Sequences and leaves are values, never whole documents: a root is a document.
static_assert(adapters::wire_source<std::vector<model::file_entry>>);
static_assert(adapters::wire_destination<std::vector<std::int64_t>>);
static_assert(!adapters::document_source<std::vector<model::file_entry>>);
static_assert(!adapters::document_destination<std::vector<std::int64_t>>);
static_assert(adapters::wire_source<std::int32_t>);
static_assert(!adapters::document_source<std::int32_t>);
static_assert(!adapters::document_destination<std::string>);

// Character types are text units, not integers; float has no BSON width.
static_assert(!adapters::wire_source<shapes::char_field>);
static_assert(!adapters::wire_destination<shapes::char_field>);
static_assert(!adapters::wire_source<shapes::wchar_field>);
static_assert(!adapters::wire_destination<shapes::wchar_field>);
static_assert(!adapters::wire_source<shapes::char8_field>);
static_assert(!adapters::wire_destination<shapes::char8_field>);
static_assert(!adapters::wire_source<shapes::char16_field>);
static_assert(!adapters::wire_destination<shapes::char16_field>);
static_assert(!adapters::wire_source<shapes::char32_field>);
static_assert(!adapters::wire_destination<shapes::char32_field>);
static_assert(!adapters::wire_source<shapes::chars_field>);
static_assert(!adapters::wire_destination<shapes::chars_field>);
static_assert(!adapters::wire_source<shapes::float_field>);
static_assert(!adapters::wire_destination<shapes::float_field>);

// Element names are text: maps need std::string keys.
static_assert(!adapters::wire_source<std::map<int, int>>);
static_assert(!adapters::wire_destination<std::map<int, int>>);
static_assert(!adapters::wire_destination<std::map<std::string_view, int>>);

// The typed operations take documents, counted input and no character arrays.
template <class T, class In>
concept parsable = requires(T& out, In const& in, boost::system::error_code& ec) {
    ec = webcpp::codecs::decode_into(bson::format(), in, out).error();
};

static_assert(parsable<model::file_entry, bson::byte_view>);
static_assert(parsable<model::file_entry, std::vector<std::byte>>);
static_assert(parsable<model::file_entry, std::string_view>);
static_assert(parsable<model::file_entry, std::string>);
// NOLINTNEXTLINE(modernize-avoid-c-arrays): the type of a string literal, which is refused
static_assert(!parsable<model::file_entry, char[6]>);
static_assert(!parsable<std::vector<std::int64_t>, bson::byte_view>);

template <class T>
concept serializable = webcpp::codecs::encodable<T, bson::format>;

static_assert(serializable<model::manifest>);
static_assert(!serializable<std::vector<std::int32_t>>);
static_assert(!serializable<shapes::char_field>);

// The Wire cursor borrows its input like the native cursor.
static_assert(
    std::constructible_from<bson::wire_cursor, bson::byte_view, boost::system::error_code&>);
static_assert(std::constructible_from<bson::wire_cursor, std::vector<std::byte> const&,
                                      boost::system::error_code&>);
static_assert(!std::constructible_from<bson::wire_cursor, std::vector<std::byte>,
                                       boost::system::error_code&>);

int main() {
    return 0;
}
