// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Positive compile checks: the concepts each public type claims to model,
// the lifetime rules that hold by construction, and the Wire contracts.

#include <webcpp/data_formats/csv.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/sink.hpp>
#include <webcpp/wire/visitor.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace views = webcpp::data_formats::csv::views;
namespace wire = webcpp::wire;

namespace {

struct invalid_key {
    int value{};
};
BOOST_DESCRIBE_STRUCT(invalid_key, (), (value))

struct handler {
    bool on_table_begin(boost::system::error_code&);
    bool on_table_end(std::uint64_t, boost::system::error_code&);
    bool on_row_begin(std::uint64_t, boost::system::error_code&);
    bool on_row_end(std::uint64_t, std::uint64_t, boost::system::error_code&);
    bool on_field_part(std::string_view, std::uint64_t, boost::system::error_code&);
    bool on_field(std::string_view, std::uint64_t, boost::system::error_code&);
};

struct native {
    bool on_event(csv::event const&, boost::system::error_code&);
};

}  // namespace

template <>
inline constexpr std::string_view webcpp::wire::field_name<&invalid_key::value> = "\xc0\x80";
static_assert(!csv::table_source<invalid_key>);
static_assert(!csv::table_destination<std::vector<invalid_key>>);

// Readers.
static_assert(csv::parser_handler<handler>);
static_assert(csv::named_handler<handler> && !csv::event_handler<handler>);
static_assert(csv::parser_handler<native> && csv::event_handler<native>);
static_assert(!std::is_copy_constructible_v<csv::basic_parser<handler>>);
static_assert(wire::event_cursor<csv::wire_cursor>);
static_assert(!std::is_copy_constructible_v<csv::cursor>);
static_assert(std::is_move_constructible_v<csv::cursor>);
static_assert(std::is_trivially_copyable_v<csv::event>);

// Stable input: borrowed contiguous bytes only.
static_assert(csv::stable_input<std::string&>);
static_assert(csv::stable_input<std::string const&>);
static_assert(csv::stable_input<std::string_view>);
static_assert(csv::stable_input<std::span<std::byte const>>);
static_assert(csv::stable_input<std::vector<unsigned char>&>);
// NOLINTNEXTLINE(modernize-avoid-c-arrays): the type of a string literal
static_assert(csv::stable_input<char const (&)[4]>);
static_assert(!csv::stable_input<std::string>);
static_assert(!csv::stable_input<std::vector<char>>);
static_assert(!csv::stable_input<std::vector<int>&>);

// Views: random access, sized, borrowing ranges of values.
static_assert(std::ranges::random_access_range<views::row_range>);
static_assert(std::ranges::sized_range<views::row_range>);
static_assert(std::ranges::borrowed_range<views::row_range>);
static_assert(std::ranges::random_access_range<views::row_view>);
static_assert(std::ranges::sized_range<views::row_view>);
static_assert(std::ranges::borrowed_range<views::row_view>);
static_assert(std::ranges::forward_range<views::chunk_range>);
static_assert(std::ranges::borrowed_range<views::chunk_range>);
static_assert(std::same_as<std::ranges::range_value_t<views::row_range>, views::row_view>);
static_assert(std::same_as<std::ranges::range_value_t<views::row_view>, views::field_view>);
static_assert(std::is_trivially_copyable_v<views::field_view>);
static_assert(std::is_trivially_copyable_v<views::row_view>);
static_assert(std::is_trivially_copyable_v<views::value_view>);
static_assert(std::is_nothrow_move_constructible_v<views::document_view>);
static_assert(!std::is_copy_constructible_v<views::document_view>);
static_assert(std::is_default_constructible_v<views::row_record>);
static_assert(std::is_default_constructible_v<views::field_record>);
static_assert(csv::integer_target<int> && csv::integer_target<std::uint64_t>);
static_assert(csv::integer_target<signed char> && csv::integer_target<unsigned char>);
static_assert(!csv::integer_target<bool> && !csv::integer_target<char>);
static_assert(!csv::integer_target<char8_t> && !csv::integer_target<double>);
// A temporary document cannot lend its rows; an lvalue can.
template <class D>
concept lends = requires(D&& d) {
    std::forward<D>(d).rows();
    std::forward<D>(d).records();
    std::forward<D>(d).header();
    std::forward<D>(d).root();
};
static_assert(lends<views::document_view const&>);
static_assert(lends<views::document_view&>);
static_assert(!lends<views::document_view>);
static_assert(!lends<views::document_view const>);
// The views and the cursor refuse temporary owning input.
template <class S>
concept indexable = requires(S&& s) { csv::parse_view(std::forward<S>(s)); };
static_assert(indexable<std::string&>);
static_assert(indexable<std::string_view>);
static_assert(!indexable<std::string>);
static_assert(!indexable<std::vector<std::byte>>);
static_assert(std::is_constructible_v<csv::cursor, std::string&, boost::system::error_code&>);
static_assert(!std::is_constructible_v<csv::cursor, std::string, boost::system::error_code&>);

// Writers. An lvalue sink is referenced, an rvalue handle is held, so an
// encoder over a handle moves and returns by value.
static_assert(std::same_as<decltype(csv::encoder(std::declval<csv::span_sink&>())),
                           csv::encoder<csv::span_sink&>>);
static_assert(
    std::same_as<decltype(csv::encoder(wire::packet_sink{})), csv::encoder<wire::packet_sink>>);
static_assert(std::is_move_constructible_v<csv::encoder<wire::packet_sink>>);
static_assert(std::is_move_constructible_v<csv::encoder<csv::span_sink&>>);
static_assert(csv::byte_sink<csv::string_sink>);
static_assert(csv::byte_sink<csv::span_sink>);
static_assert(csv::byte_sink<csv::count_sink>);
static_assert(csv::byte_sink<wire::packet_sink>);
static_assert(wire::borrowing_sink<wire::packet_sink>);
static_assert(!csv::byte_sink<int>);

// Options are aggregates with designated initializers and validate at compile time.
static_assert(csv::validate(csv::dialect{}) == csv::errc::success);
static_assert(csv::validate(csv::dialect{.delimiter = ';', .quote = '\''}) == csv::errc::success);
static_assert(csv::validate(csv::dialect{.delimiter = '"'}) == csv::errc::invalid_dialect);
static_assert(csv::validate(csv::encode_options{.terminator = csv::line_break::lf}) ==
              csv::errc::invalid_dialect);
static_assert(csv::length(csv::terminator::crlf) == 2);
static_assert(csv::table_dialect.header == csv::header_row::present);
static_assert(csv::read_options{}.parsing.dialect.header == csv::header_row::present);
static_assert(csv::write_options{}.encoding.dialect.header == csv::header_row::present);
static_assert(csv::media_type_of(csv::table_dialect) == "text/csv; charset=utf-8; header=present");

// The Wire binding: leaves, no dynamic map key, no empty record.
namespace ad = csv::adapters::detail;
static_assert(ad::wire_binding::leaf<std::string> && ad::wire_binding::leaf<std::int8_t>);
static_assert(ad::wire_binding::leaf<std::uint64_t> && ad::wire_binding::leaf<double>);
static_assert(ad::wire_binding::leaf<float> && ad::wire_binding::leaf<bool>);
static_assert(!ad::wire_binding::leaf<char> && !ad::wire_binding::leaf<std::string_view>);
static_assert(!ad::wire_binding::leaf<std::vector<std::byte>> &&
              !ad::wire_binding::leaf<long double>);
static_assert(!ad::wire_binding::map_key<std::string>);
static_assert(csv::floating_target<float> && !csv::floating_target<long double>);
// Generic events, typed readers and the serializer.
static_assert(
    wire::visitor<wire::typed_reader<std::vector<std::vector<std::string>>, ad::wire_binding>>);
static_assert(csv::event_handler<csv::adapters::wire_handler<
                  wire::typed_reader<std::vector<std::vector<std::string>>, ad::wire_binding>>>);
template <class T>
concept resettable = requires(wire::basic_serializer<ad::serializer_format>& writer,
                              T const* source) { writer.reset(source); };
static_assert(!resettable<int>);
static_assert(!resettable<std::vector<int>>);
static_assert(resettable<std::vector<std::vector<int>>>);
static_assert(!std::is_copy_constructible_v<csv::serializer>);
static_assert(std::is_move_constructible_v<ad::serializer_format::pull_encoder>);

int main() {
    return 0;
}
