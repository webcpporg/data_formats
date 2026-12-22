// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include "bookkeeping.hpp"

#include <boost/core/lightweight_test.hpp>
#include <webcpp/data_formats/bencode/basic_parser.hpp>
#include <webcpp/data_formats/bencode/views.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <print>
#include <span>
#include <string>
#include <string_view>

namespace {
namespace be = webcpp::data_formats::bencode;
namespace views = be::views;
using text = std::string_view;
using code = boost::system::error_code;
constexpr text decimal = "-18446744073709551616";
constexpr text info = "d1:ni-18446744073709551616ee";
constexpr text prefix = "d4:blob256:";
constexpr std::size_t octets = 256;
constexpr std::size_t tokens = 7;

// This resource sees only requests made through the index's PMR allocator.
// A standard container's own block (bookkeeping.hpp) holds no record.
struct index_meter final : std::pmr::memory_resource {
    std::size_t allocations{}, live{}, peak{};

private:
    void* do_allocate(std::size_t n, std::size_t alignment) override {
        auto* p = std::pmr::new_delete_resource()->allocate(n, alignment);
        if (be::test::is_bookkeeping(n, alignment)) {
            return p;
        }
        ++allocations;
        live += n;
        peak = std::max(peak, live);
        return p;
    }

    void do_deallocate(void* p, std::size_t n, std::size_t alignment) override {
        if (!be::test::is_bookkeeping(n, alignment)) {
            live -= n;
        }
        std::pmr::new_delete_resource()->deallocate(p, n, alignment);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& other) const noexcept override {
        return this == &other;
    }
};

void check_index(views::document_view const& doc, text input) {
    BOOST_TEST(doc.token_count() == tokens);
    auto blob = doc.root().at("blob");
    if (!BOOST_TEST(blob.has_value())) {
        return;
    }
    auto bytes = blob->try_as_byte_string();
    if (!BOOST_TEST(bytes.has_value())) {
        return;
    }
    BOOST_TEST(bytes->size() == octets);
    BOOST_TEST(bytes->data() == be::as_bytes(input).data() + prefix.size());
    BOOST_TEST(be::as_text(*bytes) == input.substr(prefix.size(), octets));

    auto dict = doc.root().at("info");
    if (!BOOST_TEST(dict.has_value())) {
        return;
    }
    auto number = dict->at("n");
    if (!BOOST_TEST(number.has_value())) {
        return;
    }
    if (!BOOST_TEST(number->is_integer())) {
        return;
    }
    BOOST_TEST(number->get_integer() == decimal);
    BOOST_TEST(number->get_integer().data() == input.data() + input.find(decimal));
    auto const small = number->try_to_number<std::int64_t>();
    BOOST_TEST(!small && small.error() == be::errc::integer_overflow);
}

void check_views() {
    std::string input(prefix);
    for (unsigned i = 0; i < octets; ++i) {
        input.push_back(static_cast<char>(i));
    }
    input += "4:info";
    input += info;
    input += 'e';
    auto const wire = be::as_bytes(input);
    std::array<be::parser_frame, 2> frames{};
    be::parser_workspace scratch{frames};

    auto blob = views::find_view(wire, "blob", be::limits(), scratch);
    if (!BOOST_TEST(blob.has_value())) {
        return;
    }
    BOOST_TEST(blob->encoded_bytes().size() == 4 + octets);
    BOOST_TEST(blob->encoded_bytes().data() == wire.data() + prefix.size() - 4);
    BOOST_TEST(be::as_text(blob->encoded_bytes().subspan(4)) ==
               text(input).substr(prefix.size(), octets));

    auto raw = views::find_view(wire, "info", be::limits(), scratch);
    if (!BOOST_TEST(raw.has_value())) {
        return;
    }
    BOOST_TEST(be::as_text(raw->encoded_bytes()) == info);
    BOOST_TEST(raw->encoded_bytes().data() == wire.data() + input.find(info));
    BOOST_TEST(raw->source_range().end.value == wire.size() - 1);
    // A matching early field cannot hide an invalid suffix.
    BOOST_TEST(!views::find_view(wire.first(wire.size() - 1), "blob"));
    auto const shallow = views::find_view(wire, "blob", be::limits(),
                                          be::parser_workspace{std::span(frames).first(1)});
    BOOST_TEST(!shallow && shallow.error().code == be::errc::workspace_exhausted);

    std::array<views::index_record, tokens> slots{};
    auto const short_index =
        views::parse_view(wire, std::span(slots).first(tokens - 1), be::parse_options(), scratch);
    BOOST_TEST(!short_index && short_index.error().code == be::errc::workspace_exhausted);
    auto fixed = views::parse_view(wire, slots, be::parse_options(), scratch);
    if (!BOOST_TEST(fixed.has_value())) {
        return;
    }
    check_index(*fixed, input);

    index_meter meter;
    {
        auto pmr = views::parse_view(wire, be::parse_options(), &meter, scratch);
        if (!BOOST_TEST(pmr.has_value())) {
            return;
        }
        check_index(*pmr, input);
        BOOST_TEST(meter.allocations > 0 && meter.peak >= meter.live && meter.live > 0);
        std::println(
            "input={} tokens={} fixed_slot={} fixed_buffer={} frames={} "
            "pmr_allocations={} pmr_peak={} pmr_live={}",
            wire.size(), tokens, sizeof(slots[0]), sizeof(slots), sizeof(frames), meter.allocations,
            meter.peak, meter.live);
    }
    BOOST_TEST_EQ(meter.live, 0U);
}

enum class projection { pending, signed64, unsigned64, big };

// Only the application retains the decimal. The observer never stores a fragment.
struct observer {
    std::string& owned;
    projection result = projection::pending;
    std::size_t parts{}, final_size{};
    static constexpr std::size_t max_array_size = 0, max_dictionary_size = 0, max_key_size = 0,
                                 max_bytes_size = 0, max_integer_digits = 20;

    explicit observer(std::string& out) : owned(out) {}

    bool on_document_begin(code& /*unused*/) {
        owned.clear();
        return true;
    }

    bool on_document_end(code& /*unused*/) const { return result != projection::pending; }

    static bool on_array_begin(code& /*unused*/) { return false; }

    static bool on_array_end(std::size_t /*unused*/, code& /*unused*/) { return false; }

    static bool on_dictionary_begin(code& /*unused*/) { return false; }

    static bool on_dictionary_end(std::size_t /*unused*/, code& /*unused*/) { return false; }

    static bool on_key_part(be::byte_view /*unused*/, std::size_t /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_key(be::byte_view /*unused*/, std::size_t /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_bytes_part(be::byte_view /*unused*/, std::size_t /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_bytes(be::byte_view /*unused*/, std::size_t /*unused*/, code& /*unused*/) {
        return false;
    }

    bool collect(text part, std::size_t n, projection kind) {
        BOOST_TEST(result == projection::pending);
        BOOST_TEST(n == owned.size() + part.size());
        owned.append(part);
        result = kind;
        if (kind == projection::pending) {
            ++parts;
        } else {
            final_size = part.size();
        }
        return true;
    }

    bool on_integer_part(text part, std::size_t n, code& /*unused*/) {
        BOOST_TEST(!part.empty());
        return collect(part, n, projection::pending);
    }

    bool on_big_integer(text last, std::size_t n, code& /*unused*/) {
        return collect(last, n, projection::big);
    }

    bool on_int64(std::int64_t value, text last, std::size_t n, code& /*unused*/) {
        collect(last, n, projection::signed64);
        BOOST_TEST(std::to_string(value) == owned);
        return true;
    }

    bool on_uint64(std::uint64_t value, text last, std::size_t n, code& /*unused*/) {
        collect(last, n, projection::unsigned64);
        BOOST_TEST(std::to_string(value) == owned);
        return true;
    }
};

// Replace the input immediately after every write, including a standalone sign.
void feed(be::basic_parser<observer>& parser, text fragment, bool more) {
    std::string ephemeral(fragment);
    code ec;
    auto const used = parser.write_some(more, ephemeral.data(), ephemeral.size(), ec);
    ephemeral.assign(ephemeral.size(), '#');
    BOOST_TEST(!ec && used == fragment.size());
}

void check_decimal(text digits, projection expected) {
    std::string const wire = "i" + std::string(digits) + "e";
    std::string owned;
    for (std::size_t cut = 0; cut <= wire.size(); ++cut) {
        be::basic_parser<observer> parser(be::parse_options(), owned);
        feed(parser, text(wire).substr(0, cut), true);
        feed(parser, text(wire).substr(cut), false);
        BOOST_TEST(parser.done() && parser.handler().result == expected);
        BOOST_TEST(owned == digits);
        if (cut == wire.size() - 1) {
            BOOST_TEST(parser.handler().final_size == 0);
        }
    }
    {
        be::basic_parser<observer> parser(be::parse_options(), owned);
        for (std::size_t i = 0; i < wire.size(); ++i) {
            feed(parser, text(wire).substr(i, 1), i + 1 != wire.size());
            if (i <= digits.size()) {
                BOOST_TEST(owned == digits.substr(0, i));
            }
        }
        BOOST_TEST(parser.done() && parser.handler().result == expected);
        BOOST_TEST(parser.handler().parts == digits.size());
        BOOST_TEST(parser.handler().final_size == 0);
    }
    BOOST_TEST(owned == digits);
}

void check_trace() {
    std::string owned;
    be::basic_parser<observer> parser(be::parse_options(), owned);
    auto const& h = parser.handler();
    feed(parser, "i", true);
    BOOST_TEST(owned.empty() && h.parts == 0);
    feed(parser, "-", true);
    BOOST_TEST(owned == "-" && h.parts == 1);
    feed(parser, decimal.substr(1), true);
    BOOST_TEST(owned == decimal && h.parts == 2 && h.result == projection::pending);
    feed(parser, "e", false);
    BOOST_TEST(parser.done() && h.result == projection::big && h.final_size == 0);
}

void check_limits() {
    for (text const wire : {"i-184467440737095516160e", "i-18446744073709551616"}) {
        std::string owned;
        be::basic_parser<observer> parser(be::parse_options(), owned);
        code ec;
        parser.write_some(false, wire.data(), wire.size(), ec);
        BOOST_TEST(ec == (wire.back() == 'e' ? be::errc::digit_limit_exceeded
                                             : be::errc::incomplete_document));
        BOOST_TEST(!parser.done() && parser.handler().result == projection::pending);
    }
}
}  // namespace

int main() {
    check_views();
    check_decimal(decimal, projection::big);
    check_decimal("18446744073709551616", projection::big);
    check_decimal("-9223372036854775808", projection::signed64);
    check_decimal("18446744073709551615", projection::unsigned64);
    check_trace();
    check_limits();
    return boost::report_errors();
}
