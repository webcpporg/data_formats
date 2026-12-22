// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Compile-time contracts: range concepts of the views, borrowing rules of the
// factories, the Wire cursor concept and the encoder's sink requirement.

#include <webcpp/data_formats/bson.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/sink.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <memory_resource>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace views = bson::views;
namespace wire = webcpp::wire;

template <class R>
concept borrowed_forward =
    std::ranges::view<R> && std::ranges::borrowed_range<R> && std::ranges::sized_range<R const> &&
    std::ranges::common_range<R const> && std::ranges::forward_range<R const>;

static_assert(borrowed_forward<views::array_view>);
static_assert(borrowed_forward<views::object_view>);
static_assert(!std::ranges::bidirectional_range<views::array_view>);
static_assert(std::same_as<std::ranges::range_value_t<views::array_view>, views::value_view>);
static_assert(std::same_as<std::ranges::range_value_t<views::object_view>,
                           std::pair<std::string_view, views::value_view>>);
static_assert(std::copyable<views::value_view>);
static_assert(!std::copy_constructible<views::document_view>);
static_assert(std::move_constructible<views::document_view>);
static_assert(!std::ranges::borrowed_range<views::document_view>);

// The factories borrow: lvalue containers and spans yes, temporaries and text no.
template <class R>
concept indexable = requires(R&& input) { views::parse_view(static_cast<R&&>(input)); };

static_assert(indexable<std::span<std::byte const>>);
static_assert(indexable<std::vector<std::byte> const&>);
static_assert(indexable<std::vector<unsigned char>&>);
static_assert(!indexable<std::vector<std::byte>>);
static_assert(!indexable<std::string&>);
static_assert(!indexable<std::string_view>);
static_assert(!indexable<std::vector<int>&>);

template <class P>
concept resource_argument = requires(bson::byte_view input, P p) { views::parse_view(input, p); };

static_assert(resource_argument<std::pmr::memory_resource*>);
static_assert(resource_argument<std::nullptr_t>);
static_assert(!resource_argument<std::pmr::memory_resource const*>);
static_assert(!resource_argument<int*>);

template <class D>
concept rooted = requires(D&& d) { static_cast<D&&>(d).root(); };

static_assert(rooted<views::document_view&>);
static_assert(rooted<views::document_view const&>);
static_assert(!rooted<views::document_view>);

// A cursor needs stable input; the adapter is a Wire cursor.
static_assert(std::constructible_from<bson::cursor, bson::byte_view, boost::system::error_code&>);
static_assert(
    !std::constructible_from<bson::cursor, std::vector<std::byte>, boost::system::error_code&>);
static_assert(wire::event_cursor<bson::wire_cursor>);

// The encoder needs a seekable sink.
static_assert(bson::encoder_sink<wire::span_sink>);
static_assert(bson::encoder_sink<wire::append_sink<std::string>>);
static_assert(bson::encoder_sink<wire::append_sink<std::vector<std::byte>>>);
static_assert(bson::encoder_sink<wire::count_sink>);
static_assert(!bson::encoder_sink<wire::packet_sink>);

template <class S>
concept encodable = requires { typename bson::encoder<S>; };

static_assert(encodable<wire::span_sink>);
static_assert(!encodable<wire::packet_sink>);

// Integer access is exact and excludes bool.
template <class T>
concept integer_readable = requires(views::value_view v) { v.to_integer<T>(); };

static_assert(integer_readable<std::int8_t>);
static_assert(integer_readable<std::uint64_t>);
static_assert(!integer_readable<bool>);
static_assert(!integer_readable<double>);

int main() {
    return 0;
}
