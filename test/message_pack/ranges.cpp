// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Compile-time contracts: range and view concepts, lifetimes, the Wire
// cursor and sink concepts, and the integer types the API admits.

#include <webcpp/data_formats/message_pack.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/sink.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mp = webcpp::data_formats::message_pack;
namespace mv = webcpp::data_formats::message_pack::views;
namespace wire = webcpp::wire;

template <class R>
concept borrowed_forward =
    std::ranges::view<R> && std::ranges::borrowed_range<R> && std::ranges::sized_range<R const> &&
    std::ranges::forward_range<R const> && std::ranges::common_range<R const>;

static_assert(borrowed_forward<mv::array_view>);
static_assert(borrowed_forward<mv::map_view>);
static_assert(std::same_as<std::ranges::range_value_t<mv::array_view>, mv::value_view>);
static_assert(std::same_as<std::ranges::range_value_t<mv::map_view>,
                           std::pair<mv::value_view, mv::value_view>>);
static_assert(
    std::ranges::forward_range<decltype(mv::descendants(std::declval<mv::value_view>()))>);
static_assert(std::copyable<mv::value_view>);
static_assert(!std::copy_constructible<mv::document_view>);
static_assert(std::move_constructible<mv::document_view>);

// Views borrow stable input only.
template <class R>
concept indexable = requires(R&& input) { mv::parse_view(static_cast<R&&>(input)); };
static_assert(indexable<std::span<std::byte const>>);
static_assert(indexable<std::vector<std::byte> const&>);
static_assert(indexable<std::vector<std::byte>&>);
static_assert(indexable<std::array<std::byte, 4>&>);
static_assert(!indexable<std::vector<std::byte>>);
static_assert(!indexable<std::string>);
static_assert(!indexable<std::string&>);
static_assert(!indexable<std::vector<std::uint8_t>&>);

// A temporary document cannot lend its root.
template <class D>
concept navigable = requires(D&& d) { static_cast<D&&>(d).root(); };
static_assert(navigable<mv::document_view&>);
static_assert(navigable<mv::document_view const&>);
static_assert(!navigable<mv::document_view>);
static_assert(!navigable<mv::document_view const>);

// The cursor binds stable input only and serves Wire algorithms.
static_assert(wire::event_cursor<mp::cursor>);
static_assert(std::constructible_from<mp::cursor, std::vector<std::byte> const&>);
static_assert(std::constructible_from<mp::cursor, mp::byte_view>);
static_assert(!std::constructible_from<mp::cursor, std::vector<std::byte>>);
static_assert(
    !std::constructible_from<mp::cursor, std::vector<std::byte>, boost::system::error_code&>);
static_assert(std::convertible_to<mp::event, wire::event>);

// Sinks are the Wire sinks.
static_assert(mp::byte_sink<mp::span_sink>);
static_assert(mp::byte_sink<mp::count_sink>);
static_assert(mp::byte_sink<mp::append_sink<std::string>>);
static_assert(mp::byte_sink<wire::packet_sink>);
static_assert(wire::borrowing_sink<wire::packet_sink>);

// Encoders reference an lvalue sink and hold an rvalue one, so they move freely.
static_assert(std::same_as<decltype(mp::encoder(std::declval<mp::span_sink&>())),
                           mp::encoder<mp::span_sink&>>);
static_assert(std::same_as<decltype(mp::encoder(std::declval<mp::count_sink>())),
                           mp::encoder<mp::count_sink>>);
static_assert(
    std::same_as<decltype(mp::encoder(std::declval<mp::count_sink&>(), mp::encode_options{})),
                 mp::encoder<mp::count_sink&>>);
static_assert(std::move_constructible<mp::encoder<wire::packet_sink>>);
static_assert(std::move_constructible<mp::encoder<mp::span_sink&>>);
static_assert(!std::copy_constructible<mp::encoder<wire::packet_sink>>);

// Integers: every integral type except bool and the character types.
template <class T>
concept encodable = requires(mp::encoder<mp::count_sink>& e, T v) { e.integer(v); };
static_assert(encodable<int> && encodable<std::uint64_t> && encodable<std::int8_t>);
static_assert(encodable<signed char> && encodable<unsigned char>);
static_assert(!encodable<bool> && !encodable<char> && !encodable<char8_t>);
static_assert(!encodable<char16_t> && !encodable<char32_t> && !encodable<wchar_t>);
template <class T>
concept readable = requires(mv::value_view v) { v.as_integer<T>(); };
static_assert(readable<short> && readable<std::uint32_t>);
static_assert(!readable<bool> && !readable<char>);

// Every format of the table has its traits.
static_assert(mp::head_size(mp::format::ext32) == 6);
static_assert(mp::kind_of(mp::format::fixext16) == mp::kind::ext);
static_assert(!mp::format_of(0xc1).has_value());
static_assert(*mp::format_of(0xd9) == mp::format::str8);

int main() {
    return 0;
}
