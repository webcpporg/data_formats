// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Positive and negative concept checks of the public types: Wire contracts,
// sinks, borrowed ranges, lifetime rules and argument constraints.

#include <webcpp/data_formats/ubjson.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/sink.hpp>

#include <boost/describe.hpp>
#include <boost/system/is_error_code_enum.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace ub = webcpp::data_formats::ubjson;
namespace bv = webcpp::data_formats::ubjson::views;
namespace wire = webcpp::wire;

// The cursor follows the Wire cursor contract; its events project onto Wire events.
static_assert(wire::event_cursor<ub::cursor>);
static_assert(std::is_trivially_copyable_v<ub::event>);
static_assert(std::convertible_to<ub::event, wire::event>);

// The encoder writes through Wire sinks and lends payload to borrowing ones.
static_assert(ub::byte_sink<ub::span_sink>);
static_assert(ub::byte_sink<ub::count_sink>);
static_assert(ub::byte_sink<ub::append_sink<std::string>>);
static_assert(ub::byte_sink<ub::append_sink<std::vector<std::byte>>>);
static_assert(wire::borrowing_sink<ub::packet_sink>);
static_assert(!ub::byte_sink<int>);

// Encoder results are contextually convertible to bool, as the Wire writer protocols need.
using enc = ub::encoder<ub::count_sink>;
static_assert(std::constructible_from<bool, enc::result_type>);

// Integers are integers: bool and character types have their own operations.
template <class T>
concept encodes_integer = requires(enc& e, T v) { e.integer(v); };
static_assert(encodes_integer<int>);
static_assert(encodes_integer<std::int8_t>);
static_assert(encodes_integer<unsigned long long>);
static_assert(encodes_integer<std::uint64_t>);
static_assert(!encodes_integer<bool>);
static_assert(!encodes_integer<char>);
static_assert(!encodes_integer<char8_t>);
static_assert(!encodes_integer<double>);

template <class T>
concept reads_integer = requires(bv::value_view v) { v.template as_integer<T>(); };
static_assert(reads_integer<int>);
static_assert(reads_integer<std::uint64_t>);
static_assert(!reads_integer<bool>);
static_assert(!reads_integer<char>);

// Borrowed forward ranges with constant-time size.
template <class R>
concept borrowed_forward =
    std::ranges::view<R> && std::ranges::borrowed_range<R> && std::ranges::sized_range<R const> &&
    std::ranges::common_range<R const> && std::ranges::forward_range<R const>;
static_assert(borrowed_forward<bv::array_view>);
static_assert(borrowed_forward<bv::object_view>);
static_assert(!std::ranges::bidirectional_range<bv::array_view>);
static_assert(std::same_as<std::ranges::range_value_t<bv::array_view>, bv::value_view>);
static_assert(std::same_as<std::ranges::range_value_t<bv::object_view>,
                           std::pair<std::string_view, bv::value_view>>);
static_assert(std::copyable<bv::value_view>);
static_assert(!std::ranges::view<bv::value_view>);

// Documents move but never copy; only an lvalue lends its root.
static_assert(std::move_constructible<bv::document_view>);
static_assert(!std::copy_constructible<bv::document_view>);
static_assert(!std::is_move_assignable_v<bv::document_view>);
template <class D>
concept navigable = requires(D&& d) { static_cast<D&&>(d).root(); };
static_assert(navigable<bv::document_view&>);
static_assert(navigable<bv::document_view const&>);
static_assert(!navigable<bv::document_view>);
static_assert(!navigable<bv::document_view const>);

// Indexes and cursors borrow stable bytes only.
template <class R>
concept indexable = requires(R&& r) { ub::parse_view(static_cast<R&&>(r)); };
static_assert(indexable<std::span<std::byte const>>);
static_assert(indexable<std::vector<std::byte>&>);
static_assert(indexable<std::vector<std::byte> const&>);
static_assert(!indexable<std::vector<std::byte>>);
static_assert(!indexable<std::string&>);
static_assert(!indexable<std::vector<double>&>);
static_assert(std::constructible_from<ub::cursor, std::vector<std::byte>&>);
static_assert(std::constructible_from<ub::cursor, std::span<std::byte const>>);
static_assert(!std::constructible_from<ub::cursor, std::vector<std::byte>>);

// Caller storage for indexes: mutable, borrowed spans of slots.
template <class I>
concept index_storage =
    requires(std::span<std::byte const> in, I&& i) { ub::parse_view(in, static_cast<I&&>(i)); };
static_assert(index_storage<std::span<bv::index_record>>);
static_assert(index_storage<std::vector<bv::index_record>&>);
static_assert(!index_storage<std::vector<bv::index_record>>);
static_assert(!index_storage<std::vector<bv::index_record> const&>);

// Errors.
static_assert(boost::system::is_error_code_enum<ub::errc>::value);
static_assert(static_cast<int>(ub::errc::sink_rejected) == 35);

// The Wire mapping: what is a source and a destination.
namespace {
namespace mapping {
struct entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(entry, (), (name, size))

struct holder {
    std::vector<entry> files;
    std::map<std::string, std::vector<std::byte>> blobs;
    float f{};
    double d{};
    bool b{};
    std::byte one{};
};
BOOST_DESCRIBE_STRUCT(holder, (), (files, blobs, f, d, b, one))

struct letter {
    char c{};
};
BOOST_DESCRIBE_STRUCT(letter, (), (c))

struct invalid_key {
    int value{};
};
BOOST_DESCRIBE_STRUCT(invalid_key, (), (value))

struct empty {};
BOOST_DESCRIBE_STRUCT(empty, (), ())
}  // namespace mapping
}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&mapping::invalid_key::value> =
    "\xed\xa0\x80";

static_assert(!ub::adapters::source<mapping::invalid_key>);
static_assert(!ub::adapters::destination<std::vector<mapping::invalid_key>>);
static_assert(ub::adapters::source<mapping::entry> && ub::adapters::destination<mapping::entry>);
static_assert(ub::adapters::source<mapping::holder> && ub::adapters::destination<mapping::holder>);
static_assert(ub::adapters::source<mapping::empty> && ub::adapters::destination<mapping::empty>);
static_assert(ub::adapters::source<std::vector<std::byte>>);
static_assert(ub::adapters::destination<std::vector<std::byte>>);
static_assert(ub::adapters::source<std::unordered_map<std::string, std::string>>);
static_assert(ub::adapters::source<std::array<int, 3>>);
static_assert(!ub::adapters::destination<std::array<int, 3>>);
static_assert(!ub::adapters::source<mapping::letter>);
static_assert(!ub::adapters::source<char>);
static_assert(!ub::adapters::source<std::map<int, int>>);
static_assert(!ub::adapters::destination<std::multimap<std::string, int>>);
static_assert(!ub::adapters::source<std::vector<bool>>);
static_assert(!ub::adapters::source<long double>);
static_assert(!ub::adapters::source<wchar_t> && !ub::adapters::source<char8_t>);
#ifdef __SIZEOF_INT128__
static_assert(!ub::adapters::source<__int128> && !ub::adapters::destination<unsigned __int128>);
#endif
static_assert(wire::visitor<ub::adapters::typed_reader<mapping::entry>>);
// The serializer is the shared Wire engine; it borrows its source, so it is not copied.
static_assert(
    std::same_as<ub::serializer, wire::basic_serializer<ub::adapters::detail::serializer_format>>);
static_assert(!std::copy_constructible<ub::serializer>);
// The incremental typed parser is the push parser over the Wire handler.
static_assert(std::same_as<ub::parser_for<mapping::entry>,
                           ub::basic_parser<ub::adapters::wire_handler<
                               ub::adapters::detail::typed_visitor<mapping::entry>>>>);

int main() {
    return 0;
}
