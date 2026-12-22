// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Borrowed views: exact encoded intervals, payload access, typed accessors,
// ranges, optimized arrays without slots, PMR and fixed storage, limits.

#include "bookkeeping.hpp"
#include "vectors.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <print>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace test;
namespace views = ub::views;

views::document_view index(bytes const& in) {
    auto doc = ub::parse_view(in);
    if (!doc) {
        std::println("parse_view: {} at {}", doc.error().code.message(), doc.error().offset);
        std::abort();
    }
    return std::move(*doc);
}

std::string enc(views::value_view v) {
    return to_hex(v.encoded_bytes());
}

std::string pay(views::value_view v) {
    return to_hex(v.payload_bytes());
}

void encoded_intervals() {
    // {"oc":[0,1],"t":[$I#2 256 -256],"s":"hi"} with no-op bytes around the root.
    auto const in =
        hex("4e 7b 55 02 6f 63 5b 23 55 02 55 00 55 01 55 01 74 5b 24 49 23 55 02 01 00 ff 00 "
            "55 01 73 53 55 02 68 69 7d 4e");
    auto const doc = index(in);
    auto const root = doc.root();
    BOOST_TEST(root.source_range() == (ub::source_range{1, 36}));
    BOOST_TEST(root.encoded_bytes().data() == in.data() + 1);
    auto const obj = *root.as_object();
    BOOST_TEST_EQ(obj.size(), 3u);
    BOOST_TEST(!obj.counted());
    auto it = obj.begin();
    BOOST_TEST_EQ(enc(it.key_view()), "55 02 6f 63");
    BOOST_TEST_EQ(pay(it.key_view()), "6f 63");
    auto const oc = (*it).second;
    BOOST_TEST_EQ(enc(oc), "5b 23 55 02 55 00 55 01");
    BOOST_TEST_EQ(pay(oc), "55 00 55 01");
    BOOST_TEST_EQ(enc(*oc.at(1)), "55 01");
    BOOST_TEST_EQ(pay(*oc.at(1)), "01");
    ++it;
    auto const t = (*it).second;
    BOOST_TEST_EQ(enc(t), "5b 24 49 23 55 02 01 00 ff 00");
    BOOST_TEST_EQ(pay(t), "01 00 ff 00");
    // Typed elements have no marker: their encoding is their payload.
    BOOST_TEST_EQ(enc(*t.at(1)), "ff 00");
    BOOST_TEST(t.at(1)->typed());
    BOOST_TEST(t.at(1)->source_range() == (ub::source_range{25, 27}));
    BOOST_TEST_EQ(*t.at(1)->as_integer<int>(), -256);
    ++it;
    BOOST_TEST_EQ((*it).first, "s");
    BOOST_TEST_EQ(enc((*it).second), "53 55 02 68 69");
    BOOST_TEST_EQ(*(*it).second.as_string(), "hi");
    ++it;
    BOOST_TEST(it == obj.end());
    // An unsized container's payload excludes its closing marker.
    BOOST_TEST_EQ(pay(root), to_hex(ub::byte_view(in).subspan(2, 33)));
    // Slices borrow the input itself.
    BOOST_TEST(oc.encoded_bytes().data() == in.data() + 6);
}

void typed_arrays_without_slots() {
    // 512 false values: one slot; elements are addressed arithmetically.
    auto const in = hex("5b 24 46 23 49 02 00");
    auto const doc = index(in);
    BOOST_TEST_EQ(doc.record_count(), 1u);
    auto const a = *doc.root().as_array();
    BOOST_TEST_EQ(a.size(), 512u);
    BOOST_TEST(a.element_type() == ub::marker::boolean_false);
    BOOST_TEST(a.counted());
    BOOST_TEST_EQ(*a.at(511)->as_bool(), false);
    BOOST_TEST(a.at(512).error() == ub::errc::index_out_of_range);
    BOOST_TEST(a.at(5)->encoded_bytes().empty());
    std::size_t n = 0;
    for (auto const v : a) {
        n += static_cast<std::size_t>(v.is_bool());
    }
    BOOST_TEST_EQ(n, 512u);
    // A large binary payload costs one slot too.
    bytes blob = hex("5b 24 55 23 6c 00 01 00 00");
    blob.resize(blob.size() + 65536, std::byte{0x4e});
    auto const big = index(blob);
    BOOST_TEST_EQ(big.record_count(), 1u);
    auto const bin = *big.root().as_binary();
    BOOST_TEST_EQ(bin.size(), 65536u);
    BOOST_TEST(bin.data() == blob.data() + 9);
    BOOST_TEST_EQ(*big.root().at(65535)->as_integer<int>(), 0x4e);
    // 2^24 - 1 nulls in 9 bytes: with the root, exactly the default value budget;
    // one slot and no work per element. One more element exceeds the budget.
    auto const nulls = hex("5b 24 5a 23 6c 00 ff ff ff");
    auto const many = index(nulls);
    BOOST_TEST_EQ(many.record_count(), 1u);
    BOOST_TEST_EQ(many.root().as_array()->size(), (std::size_t{1} << 24U) - 1);
    BOOST_TEST(many.root().at((std::size_t{1} << 24U) - 2)->is_null());
    auto const too_many = hex("5b 24 5a 23 6c 01 00 00 00");
    BOOST_TEST(ub::parse_view(too_many).error().code == ub::errc::value_limit_exceeded);
    // Only [$U#n is binary.
    auto const ints = hex("5b 24 69 23 55 01 05");
    auto const ints_doc = index(ints);
    auto const ints_root = ints_doc.root();
    BOOST_TEST(ints_root.as_binary().error() == ub::errc::type_mismatch);
    auto const plain = hex("5b 55 01 5d");
    auto const plain_doc = index(plain);
    auto const plain_root = plain_doc.root();
    BOOST_TEST(plain_root.as_binary().error() == ub::errc::type_mismatch);
    // Variable-size optimized elements keep one slot each.
    auto const strings = hex("5b 24 53 23 55 02 55 01 61 55 00");
    auto const s = index(strings);
    BOOST_TEST_EQ(s.record_count(), 3u);
    BOOST_TEST_EQ(enc(*s.root().at(0)), "55 01 61");
    BOOST_TEST_EQ(*s.root().at(0)->as_string(), "a");
}

void accessors() {
    auto const in =
        hex("5b 55 ff 69 80 4c 7f ff ff ff ff ff ff ff 64 3f 80 00 00 44 3f b9 99 99 99 99 99 9a "
            "44 3f f0 00 00 00 00 00 00 43 61 54 5a "
            "48 55 13 39 32 32 33 33 37 32 30 33 36 38 35 34 37 37 35 38 30 38 "
            "48 55 03 31 2e 35 48 55 05 31 2e 30 65 31 48 55 02 2d 30 48 55 04 31 65 32 30 "
            "44 7f f8 00 00 00 00 00 01 44 7f f8 00 00 20 00 00 00 64 ff a0 00 01 5d");
    auto const doc = index(in);
    auto a = *doc.root().as_array();
    auto const at = [&](std::size_t i) { return *a.at(i); };
    BOOST_TEST_EQ(*at(0).as_integer<std::uint8_t>(), 255);
    BOOST_TEST(at(0).as_integer<std::int8_t>().error() == ub::errc::integer_overflow);
    BOOST_TEST_EQ(*at(1).as_integer<std::int8_t>(), -128);
    BOOST_TEST(at(1).as_integer<unsigned>().error() == ub::errc::integer_overflow);
    BOOST_TEST_EQ(*at(2).as_integer<std::int64_t>(), (std::numeric_limits<std::int64_t>::max)());
    BOOST_TEST(at(2).as_integer<std::int32_t>().error() == ub::errc::integer_overflow);
    BOOST_TEST_EQ(*at(3).as_float(), 1.0f);
    BOOST_TEST_EQ(*at(3).as_double(), 1.0);
    BOOST_TEST(at(3).as_integer<int>().error() == ub::errc::type_mismatch);
    // 0.1 has no exact float; 1.0 has.
    BOOST_TEST(at(4).as_float().error() == ub::errc::unsupported_value);
    BOOST_TEST_EQ(*at(4).as_double(), 0.1);
    BOOST_TEST_EQ(*at(5).as_float(), 1.0f);
    BOOST_TEST_EQ(*at(6).as_char(), 'a');
    BOOST_TEST_EQ(*at(6).as_string(), "a");
    BOOST_TEST(at(6).as_integer<int>().error() == ub::errc::type_mismatch);
    BOOST_TEST_EQ(*at(7).as_bool(), true);
    BOOST_TEST(at(7).as_integer<int>().error() == ub::errc::type_mismatch);
    BOOST_TEST(at(8).is_null());
    BOOST_TEST(at(8).as_bool().error() == ub::errc::type_mismatch);
    // H converts exactly by value, never by rounding; the spelling is preserved.
    BOOST_TEST_EQ(*at(9).as_high_precision(), "9223372036854775808");
    BOOST_TEST(at(9).integral_spelling());
    BOOST_TEST_EQ(*at(9).as_integer<std::uint64_t>(), 9223372036854775808ULL);
    BOOST_TEST(at(9).as_integer<std::int64_t>().error() == ub::errc::integer_overflow);
    BOOST_TEST(at(10).as_integer<int>().error() == ub::errc::unsupported_value);
    BOOST_TEST(!at(10).integral_spelling());
    BOOST_TEST_EQ(*at(11).as_integer<int>(), 10);
    BOOST_TEST_EQ(*at(11).as_high_precision(), "1.0e1");
    BOOST_TEST_EQ(*at(12).as_integer<unsigned>(), 0u);
    BOOST_TEST(at(13).as_integer<std::uint64_t>().error() == ub::errc::integer_overflow);
    BOOST_TEST(at(9).as_string().error() == ub::errc::type_mismatch);
    // NaN payloads survive exactly: double keeps every bit, float takes a
    // NaN only when its payload fits, and d widens without quieting.
    BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(*at(14).as_double()), 0x7ff8000000000001ULL);
    BOOST_TEST(at(14).as_float().error() == ub::errc::unsupported_value);
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(*at(15).as_float()), 0x7fc00001U);
    BOOST_TEST_EQ(std::bit_cast<std::uint32_t>(*at(16).as_float()), 0xffa00001U);
    BOOST_TEST_EQ(std::bit_cast<std::uint64_t>(*at(16).as_double()), 0xfff4000020000000ULL);
    auto const scalars_root = doc.root();
    BOOST_TEST(scalars_root.at("k").error() == ub::errc::type_mismatch);
    BOOST_TEST(at(0).at(0).error() == ub::errc::type_mismatch);
}

void exact_number_conversion() {
    namespace d = ub::detail;
    BOOST_TEST_EQ(*d::number_to_integer<int>("12.50e1"), 125);
    BOOST_TEST_EQ(*d::number_to_integer<int>("-0.0"), 0);
    BOOST_TEST_EQ(*d::number_to_integer<std::int64_t>("-9223372036854775808"),
                  (std::numeric_limits<std::int64_t>::min)());
    BOOST_TEST(d::number_to_integer<std::int64_t>("-9223372036854775809").error() ==
               ub::errc::integer_overflow);
    BOOST_TEST_EQ(*d::number_to_integer<std::uint64_t>("18446744073709551615"),
                  (std::numeric_limits<std::uint64_t>::max)());
    BOOST_TEST(d::number_to_integer<std::uint64_t>("18446744073709551616").error() ==
               ub::errc::integer_overflow);
    BOOST_TEST(d::number_to_integer<int>("1e-999999999999").error() == ub::errc::unsupported_value);
    BOOST_TEST(d::number_to_integer<int>("1e999999999999").error() == ub::errc::integer_overflow);
    BOOST_TEST_EQ(*d::number_to_integer<int>("0e999999999999"), 0);
    BOOST_TEST(d::number_to_integer<int>("01").error() == ub::errc::invalid_number);
    BOOST_TEST(d::number_to_integer<unsigned>("-1").error() == ub::errc::integer_overflow);
    BOOST_TEST_EQ(*d::number_to_integer<std::int8_t>("-128"), -128);
    BOOST_TEST(d::number_to_integer<std::int8_t>("128").error() == ub::errc::integer_overflow);
}

void objects() {
    // Duplicate keys are kept as on the wire; lookups find the first.
    auto const in = hex("7b 55 01 61 55 01 55 01 61 55 02 55 00 5a 7d");
    auto const doc = index(in);
    auto const o = *doc.root().as_object();
    BOOST_TEST_EQ(o.size(), 3u);
    BOOST_TEST_EQ(*o.at("a")->as_integer<int>(), 1);
    BOOST_TEST(o.at("")->is_null());
    BOOST_TEST(o.at("b").error() == ub::errc::key_not_found);
    auto const object_root = doc.root();
    BOOST_TEST(object_root.at("a")->is_integer());
    BOOST_TEST(object_root.at(0).error() == ub::errc::type_mismatch);
    std::vector<std::string> keys;
    for (auto [k, v] : o) {
        keys.emplace_back(k);
    }
    BOOST_TEST((keys == std::vector<std::string>{"a", "a", ""}));
    // Optimized objects: values of Z T F have no bytes.
    auto const typed = hex("7b 24 54 23 55 02 55 01 78 55 01 79");
    auto const td = index(typed);
    auto const tobj = *td.root().as_object();
    BOOST_TEST(tobj.element_type() == ub::marker::boolean_true);
    BOOST_TEST_EQ(*tobj.at("y")->as_bool(), true);
    BOOST_TEST(tobj.at("y")->encoded_bytes().empty());
    BOOST_TEST(tobj.at("y")->source_range() == (ub::source_range{12, 12}));
    // Keys use std::views projections like a map.
    std::string joined;
    for (auto const k : tobj | std::views::keys) {
        joined += k;
    }
    BOOST_TEST_EQ(joined, "xy");
}

void nested_optimized() {
    auto const in = hex("5b 24 5b 23 55 02 24 55 23 55 02 01 02 23 55 01 5b 24 55 23 55 01 07");
    auto const doc = index(in);
    auto const outer = *doc.root().as_array();
    BOOST_TEST_EQ(outer.size(), 2u);
    auto const first = *outer.at(0);
    BOOST_TEST(first.typed());
    BOOST_TEST_EQ(enc(first), "24 55 23 55 02 01 02");
    BOOST_TEST_EQ(to_hex(*first.as_binary()), "01 02");
    auto const second = *outer.at(1);
    BOOST_TEST_EQ(enc(second), "23 55 01 5b 24 55 23 55 01 07");
    BOOST_TEST(!second.at(0)->typed());
    BOOST_TEST_EQ(to_hex(*second.at(0)->as_binary()), "07");
}

// Count only allocations through this resource. A standard container's own block, which the
// MSVC STL's debug containers allocate through their allocator when constructed or moved
// (bookkeeping.hpp), is no allocation of the index: it is left out of the count, not of the
// live bytes.
struct tracked final : std::pmr::memory_resource {
    std::size_t live{}, allocations{};

private:
    void* do_allocate(std::size_t n, std::size_t a) override {
        if (!is_bookkeeping(n, a)) {
            ++allocations;
        }
        live += n;
        return std::pmr::new_delete_resource()->allocate(n, a);
    }

    void do_deallocate(void* p, std::size_t n, std::size_t a) override {
        live -= n;
        std::pmr::new_delete_resource()->deallocate(p, n, a);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& o) const noexcept override {
        return this == &o;
    }
};

void pmr() {
    auto const in = hex("7b 55 01 61 5b 55 01 55 02 5d 7d");
    tracked memory;
    {
        auto parsed = ub::parse_view(in, &memory);
        if (!BOOST_TEST(parsed.has_value())) {
            return;
        }
        BOOST_TEST(memory.live > 0);
        auto const before = memory.allocations;
        auto const root = parsed->root();
        // Moving the document moves no slot: earlier handles stay valid.
        auto const doc = std::move(*parsed);
        BOOST_TEST_EQ(memory.allocations, before);
        BOOST_TEST_EQ(doc.record_count(), 5u);
        BOOST_TEST_EQ(*root.at("a")->at(1)->as_integer<int>(), 2);
        BOOST_TEST(doc.source().data() == in.data());
    }
    BOOST_TEST_EQ(memory.live, 0u);
    // A failed build publishes nothing and frees everything.
    auto const bad = hex("7b 55 01 61 5b 55 01 41");
    BOOST_TEST(ub::parse_view(bad, &memory).error().code == ub::errc::invalid_marker);
    BOOST_TEST_EQ(memory.live, 0u);
#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
    auto const refused = ub::parse_view(in, std::pmr::null_memory_resource());
    BOOST_TEST(!refused && refused.error().code == ub::errc::allocation_failure);
    BOOST_TEST(!refused && refused.error().offset == 0);
#endif
    // A null resource is refused.
    std::pmr::memory_resource* none = nullptr;
    BOOST_TEST(ub::parse_view(in, none).error().code == ub::errc::invalid_argument);
    BOOST_TEST(ub::parse_view(in, nullptr).error().code == ub::errc::invalid_argument);
    // The initial estimate is capped by the input and never limits growth.
    ub::parse_options hint;
    hint.initial_index_capacity = 2;
    tracked small;
    auto const grown = ub::parse_view(in, hint, &small);
    BOOST_TEST(grown.has_value());
    BOOST_TEST(small.allocations > 1);
}

void fixed_storage() {
    auto const in = hex("7b 55 01 61 5b 55 01 55 02 5d 7d");
    std::array<views::index_record, 5> exact{};
    auto doc = ub::parse_view(in, exact);
    if (!BOOST_TEST(doc.has_value())) {
        return;
    }
    BOOST_TEST_EQ(doc->record_count(), 5u);
    BOOST_TEST_EQ(*doc->root().at("a")->at(0)->as_integer<int>(), 1);
    std::array<views::index_record, 4> short_by_one{};
    auto const none = ub::parse_view(in, short_by_one);
    BOOST_TEST(none.error().code == ub::errc::workspace_exhausted);
    BOOST_TEST_EQ(none.error().offset, 7u);
    // Caller frames bound the nesting as well.
    std::array<ub::parser_frame, 1> one{};
    auto const shallow = ub::parse_view(in, exact, {}, ub::parser_workspace{one});
    BOOST_TEST(shallow.error().code == ub::errc::workspace_exhausted);
    BOOST_TEST_EQ(shallow.error().offset, 4u);
    std::vector<views::index_record> spare(8);
    BOOST_TEST(ub::parse_view(in, std::span<views::index_record>(spare)).has_value());
}

void view_limits() {
    auto const run = [](std::string const& h, auto&& set) {
        ub::parse_options o;
        set(o.limits);
        auto const in = hex(h);
        auto const r = ub::parse_view(in, o);
        return r ? code{} : r.error().code;
    };
    BOOST_TEST(run("5b 5b 5d 5d", [](auto& l) { l.max_depth = 1; }) ==
               ub::errc::depth_limit_exceeded);
    BOOST_TEST(run("5b 5a 5a 5d", [](auto& l) { l.max_values = 2; }) ==
               ub::errc::value_limit_exceeded);
    BOOST_TEST(run("5b 24 5a 23 55 03", [](auto& l) { l.max_values = 3; }) ==
               ub::errc::value_limit_exceeded);
    BOOST_TEST(!run("5b 24 5a 23 55 03", [](auto& l) { l.max_values = 4; }));
    BOOST_TEST(run("7b 24 5a 23 55 02 55 00 55 00", [](auto& l) { l.max_values = 4; }) ==
               ub::errc::value_limit_exceeded);
    BOOST_TEST(run("5b 24 5a 23 55 03", [](auto& l) { l.max_container_elements = 2; }) ==
               ub::errc::element_limit_exceeded);
    BOOST_TEST(run("53 55 03 61 62 63", [](auto& l) { l.max_document_size = 5; }) ==
               ub::errc::document_limit_exceeded);
    BOOST_TEST(!run("53 55 03 61 62 63", [](auto& l) { l.max_document_size = 6; }));
    BOOST_TEST(run("53 55 03 61 62 63", [](auto& l) { l.max_string_size = 2; }) ==
               ub::errc::size_limit_exceeded);
}

}  // namespace

int main() {
    encoded_intervals();
    typed_arrays_without_slots();
    accessors();
    exact_number_conversion();
    objects();
    nested_optimized();
    pmr();
    fixed_storage();
    view_limits();
    BOOST_TEST(test::support_ok());
    return boost::report_errors();
}
