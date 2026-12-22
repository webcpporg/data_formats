// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The borrowed index: exact raw intervals, values (contiguous, chunks and
// scratch), ranges, header lookup, integer accessors, PMR and fixed storage,
// budgets, and lifetime across moves.

#include "harness.hpp"

#include <boost/throw_exception.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <new>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace csv = webcpp::data_formats::csv;
namespace views = webcpp::data_formats::csv::views;
using namespace std::string_view_literals;

namespace {

using test::counting_resource;

/** Report unexpected use of the default resource and still honor its storage contract. */
class unexpected_resource : public std::pmr::memory_resource {
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        BOOST_ERROR("unexpected allocation from the default resource");
        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& o) const noexcept override {
        return this == &o;
    }
};

void exact_intervals() {
    auto const inputs = std::to_array<std::string_view>({
        "a,\"b,b\",\"c\"\"d\"\r\n",
        "name,length\r\ndemo,42\r\n",
        "\"aaa\",\"b\r\nbb\",\"ccc\"\r\nzzz,yyy,xxx",
        ",\r\n\"\",\"\"\"\"\r\n\"x\"\"\"\"y\",",
        "\xE2\x82\xAC,\"\xC3\xA9\"\r\n",
    });
    for (auto const in : inputs) {
        auto doc = csv::parse_view(in);
        BOOST_TEST(doc.has_value());
        if (!doc) {
            continue;
        }
        BOOST_TEST_EQ(doc->encoded_bytes().data(), in.data());
        std::size_t covered = 0;
        for (auto const row : doc->records()) {
            BOOST_TEST_EQ(row.offset(), covered);
            BOOST_TEST_EQ(row.encoded_bytes().data(), in.data() + row.offset());
            covered += row.terminated_bytes().size();
            std::size_t at = row.offset();
            for (auto const f : row) {
                BOOST_TEST_EQ(f.offset(), at);
                BOOST_TEST_EQ(f.encoded_bytes(), in.substr(f.offset(), f.encoded_bytes().size()));
                BOOST_TEST_EQ(f.encoded_bytes().data(), in.data() + f.offset());
                at = f.offset() + f.encoded_bytes().size() + 1;
            }
        }
        BOOST_TEST_EQ(covered, in.size());
    }
}

void values_and_chunks() {
    auto const in = "plain,\"quoted\",\"x\"\"y\"\"\",\"\"\"\",\"\",\r\n"sv;
    auto doc = csv::parse_view(in);
    BOOST_TEST(doc.has_value());
    auto const row = doc->rows()[0];
    BOOST_TEST_EQ(row.size(), 6u);
    BOOST_TEST(!row[0].is_quoted());
    BOOST_TEST(row[1].is_quoted());
    BOOST_TEST_EQ(row[1].content(), "quoted");
    BOOST_TEST_EQ(row[2].content(), "x\"\"y\"\"");
    BOOST_TEST_EQ(row[2].escapes(), 2u);
    BOOST_TEST_EQ(row[2].size(), 4u);
    BOOST_TEST(!row[2].contiguous());
    std::vector<std::string_view> pieces;
    for (auto const p : row[2].chunks()) {
        pieces.push_back(p);
    }
    BOOST_TEST((pieces == std::vector<std::string_view>{"x", "\"y", "\""}));
    std::array<char, 8> scratch{};
    BOOST_TEST_EQ(*row[2].value(scratch), "x\"y\"");
    std::array<char, 3> small{};
    BOOST_TEST(row[2].value(small).error() == csv::errc::insufficient_buffer);
    // A contiguous value never touches the scratch, even an empty one.
    BOOST_TEST_EQ((*row[1].value({})).data(), in.data() + 7);
    BOOST_TEST_EQ(row[3].size(), 1u);
    BOOST_TEST(row[3].equals("\""));
    BOOST_TEST(row[4].is_quoted());
    BOOST_TEST(row[4].empty());
    BOOST_TEST(row[5].empty());
    BOOST_TEST(!row[5].is_quoted());
    BOOST_TEST(row[4].chunks().begin() == row[4].chunks().end());
    BOOST_TEST(row[2].equals("x\"y\""));
    BOOST_TEST(!row[2].equals("x\"y\"!"));
    BOOST_TEST(!row[2].equals("x\"z\""));
    std::string joined;
    row[2].append_to(joined);
    BOOST_TEST_EQ(joined, "x\"y\"");
    views::field_view const none;
    BOOST_TEST(none.empty());
    BOOST_TEST(!none.is_quoted());
}

void ranges_and_access() {
    auto const in = "k,v\r\na,1\r\nb,2\r\nc,3\r\n"sv;
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    auto doc = csv::parse_view(in, o);
    BOOST_TEST(doc.has_value());
    auto rows = doc->rows();
    static_assert(std::ranges::random_access_range<decltype(rows)>);
    static_assert(std::ranges::sized_range<decltype(rows)>);
    BOOST_TEST_EQ(rows.size(), 3u);
    BOOST_TEST_EQ(doc->records().size(), 4u);
    BOOST_TEST(doc->header()->is_header());
    BOOST_TEST(!rows[0].is_header());
    BOOST_TEST_EQ(rows[0].index(), 1u);
    BOOST_TEST_EQ(rows.end() - rows.begin(), 3);
    BOOST_TEST((*(rows.begin() + 2))[0].equals("c"));
    BOOST_TEST(rows.at(3).error() == csv::errc::index_out_of_range);
    BOOST_TEST(rows[0].at(2).error() == csv::errc::index_out_of_range);
    BOOST_TEST(rows[0].at(1)->equals("1"));
    auto const column = *doc->column("v");
    std::int64_t sum = 0;
    for (auto const r : rows) {
        sum += *r[column].try_to_integer<std::int64_t>();
    }
    BOOST_TEST_EQ(sum, 6);
    auto const big = std::ranges::count_if(
        rows, [&](views::row_view r) { return *r[column].try_to_integer<int>() >= 2; });
    BOOST_TEST_EQ(big, 2);
    auto names = rows | std::views::transform([](views::row_view r) {
                     std::string s;
                     r[0].append_to(s);
                     return s;
                 });
    BOOST_TEST((std::vector<std::string>(names.begin(), names.end()) ==
                std::vector<std::string>{"a", "b", "c"}));
    auto const fields = rows[1];
    BOOST_TEST_EQ(std::ranges::distance(fields), 2);
    BOOST_TEST((*(fields.end() - 1)).equals("2"));
    // Without a header there is no header and rows() is every record.
    auto plain = csv::parse_view(in);
    BOOST_TEST(!plain->header());
    BOOST_TEST(!plain->column("k"));
    BOOST_TEST_EQ(plain->rows().size(), 4u);
    auto empty = csv::parse_view(""sv);
    BOOST_TEST_EQ(empty->rows().size(), 0u);
    BOOST_TEST(empty->rows().empty());
}

void integers() {
    auto parse = [](std::string_view text) {
        static std::string storage;
        storage = text;
        auto doc = csv::parse_view(storage);
        BOOST_TEST(doc.has_value());
        auto const row = doc->rows()[0];
        return row[0];
    };
    // The document dies, the field view only borrows the input.
    BOOST_TEST_EQ(*parse("42").try_to_integer<std::uint64_t>(), 42u);
    BOOST_TEST_EQ(*parse("\"42\"").try_to_integer<std::uint64_t>(), 42u);
    BOOST_TEST_EQ(*parse("-42").try_to_integer<std::int32_t>(), -42);
    BOOST_TEST_EQ(*parse("007").try_to_integer<int>(), 7);
    BOOST_TEST_EQ(*parse("-0").try_to_integer<std::uint8_t>(), 0u);
    BOOST_TEST_EQ(*parse("18446744073709551615").try_to_integer<std::uint64_t>(),
                  (std::numeric_limits<std::uint64_t>::max)());
    BOOST_TEST_EQ(*parse("-9223372036854775808").try_to_integer<std::int64_t>(),
                  (std::numeric_limits<std::int64_t>::min)());
    BOOST_TEST_EQ(*parse("127").try_to_integer<std::int8_t>(), 127);
    BOOST_TEST_EQ(*parse("-128").try_to_integer<std::int8_t>(), -128);
    auto const overflow = [&](std::string_view t, auto zero) {
        auto const r = parse(t).try_to_integer<decltype(zero)>();
        return !r && r.error() == csv::errc::integer_overflow;
    };
    auto const mismatch = [&](std::string_view t, auto zero) {
        auto const r = parse(t).try_to_integer<decltype(zero)>();
        return !r && r.error() == csv::errc::type_mismatch;
    };
    BOOST_TEST(overflow("18446744073709551616", std::uint64_t{}));
    BOOST_TEST(overflow("128", std::int8_t{}));
    BOOST_TEST(overflow("-129", std::int8_t{}));
    BOOST_TEST(overflow("-1", std::uint32_t{}));
    BOOST_TEST(overflow("256", std::uint8_t{}));
    BOOST_TEST(mismatch("\r\n", int{}));
    BOOST_TEST(mismatch("\"\"", int{}));
    BOOST_TEST(mismatch("+1", int{}));
    BOOST_TEST(mismatch(" 1", int{}));
    BOOST_TEST(mismatch("1 ", int{}));
    BOOST_TEST(mismatch("-", int{}));
    BOOST_TEST(mismatch("1.0", int{}));
    BOOST_TEST(mismatch("0x10", int{}));
    BOOST_TEST(mismatch("1e3", int{}));
    BOOST_TEST(mismatch("\"1\"\"\"", int{}));
    BOOST_TEST(mismatch("--1", int{}));
    BOOST_TEST(mismatch("abc", std::uint64_t{}));
    BOOST_TEST(mismatch("-x", std::uint64_t{}));
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    BOOST_TEST_EQ(parse("5").to_integer<short>(), 5);
    BOOST_TEST_THROWS((void)parse("x").to_integer<short>(), boost::system::system_error);
#endif
}

void memory_resources() {
    auto const in = "h1,h2\r\na,\"b\"\"c\"\r\nd,e\r\n"sv;
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    unexpected_resource sentinel;
    auto* const previous = std::pmr::set_default_resource(&sentinel);
    {
        counting_resource counter;
        auto doc = csv::parse_view(in, o, &counter);
        BOOST_TEST(doc.has_value());
        BOOST_TEST(counter.allocations > 0u);
        BOOST_TEST(doc->rows()[0][1].equals("b\"c"));
        // A monotonic buffer with no upstream: the index fits in caller memory.
        std::array<std::byte, 4096> buffer{};
        std::pmr::monotonic_buffer_resource arena(buffer.data(), buffer.size(),
                                                  std::pmr::null_memory_resource());
        auto bounded = csv::parse_view(in, o, &arena);
        BOOST_TEST(bounded.has_value());
        BOOST_TEST_EQ(bounded->record_count(), 3u);
        // Fixed storage: no slot allocation; header names use the given resource.
        std::array<views::row_record, 3> rows;
        std::array<views::field_record, 6> fields;
        counting_resource names;
        auto fixed = csv::parse_view(in, rows, fields, o, &names);
        BOOST_TEST(fixed.has_value());
        BOOST_TEST_EQ(fixed->field_count(), 6u);
        BOOST_TEST(fixed->rows()[1][1].equals("e"));
        BOOST_TEST(names.allocations > 0u);
        // No header, no allocation at all.
        auto fixed_plain = csv::parse_view(in, rows, fields, csv::parse_options(),
                                           std::pmr::null_memory_resource());
        BOOST_TEST(fixed_plain.has_value());
        BOOST_TEST_EQ(fixed_plain->rows().size(), 3u);
        // Exhausted caller storage.
        auto const few_rows = csv::parse_view(in, std::span(rows).first(2), fields, o, &names);
        BOOST_TEST(few_rows.error().code == csv::errc::workspace_exhausted);
        BOOST_TEST_EQ(few_rows.error().where.offset, 17u);
        BOOST_TEST_EQ(few_rows.error().where.row, 2u);
        auto const few_fields = csv::parse_view(in, rows, std::span(fields).first(5), o, &names);
        BOOST_TEST(few_fields.error().code == csv::errc::workspace_exhausted);
        BOOST_TEST_EQ(few_fields.error().where.offset, 19u);
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
        auto* const empty = std::pmr::null_memory_resource();
        auto const refused = csv::parse_view(in, empty);
        BOOST_TEST(!refused && refused.error().code == csv::errc::allocation_failure);
        BOOST_TEST(!refused && refused.error().where.offset == 0);
        auto const no_names = csv::parse_view(in, rows, fields, o, empty);
        BOOST_TEST(!no_names && no_names.error().code == csv::errc::allocation_failure);
        // Exhaustion during normal growth is also reported.
        // Avoid losing any of the budget to initial alignment on checked iterators.
        alignas(std::max_align_t) std::array<std::byte, 64> tiny{};
        std::pmr::monotonic_buffer_resource starved(tiny.data(), tiny.size(),
                                                    std::pmr::null_memory_resource());
        auto const none = csv::parse_view(in, o, &starved);
        BOOST_TEST(none.error().code == csv::errc::allocation_failure);
#endif
    }
    std::pmr::set_default_resource(previous);
    BOOST_TEST(csv::parse_view(in, o, nullptr).error().code == csv::errc::invalid_argument);
    BOOST_TEST(csv::parse_view(in, nullptr).error().code == csv::errc::invalid_argument);
}

void header_allocation_failures() {
    // Fixed index slots isolate the growing header and its duplicate check.
    std::array<views::row_record, 2> rows;
    std::array<views::field_record, 4> fields;
    csv::parse_options options;
    options.dialect.header = csv::header_row::present;
    auto const parse = [&](std::pmr::memory_resource& names) {
        return csv::parse_view("10,20\r\n30,40\r\n"sv, rows, fields, options, &names);
    };
    auto const verify = [&](std::pmr::memory_resource& names) {
        auto const doc = parse(names);
        BOOST_TEST(doc && doc->rows().size() == 1u && doc->rows()[0][1].equals("40"));
    };
    counting_resource baseline;
    verify(baseline);
    BOOST_TEST(baseline.allocations > 0u);
    BOOST_TEST_EQ(baseline.live, 0u);
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
    BOOST_TEST(baseline.allocations >= 4u);
#endif

#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    class refuse_once final : public std::pmr::memory_resource {
        std::size_t ordinal_;

    public:
        counting_resource accepted;

        explicit refuse_once(std::size_t ordinal) : ordinal_(ordinal) {}

    private:
        void* do_allocate(std::size_t bytes, std::size_t alignment) override {
            if (accepted.allocations + 1 == ordinal_) {
                ordinal_ = 0;
                boost::throw_exception(std::bad_alloc{});
            }
            return accepted.allocate(bytes, alignment);
        }

        void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
            accepted.deallocate(p, bytes, alignment);
        }

        [[nodiscard]] bool do_is_equal(
            std::pmr::memory_resource const& other) const noexcept override {
            return this == &other;
        }
    };

    // Checked MSVC iterators request a probe and then a real proxy for each
    // vector. Include requests 2 and 4, even after a successful probe.
    for (std::size_t n = 1; n <= baseline.allocations; ++n) {
        refuse_once names(n);
        auto const failed = parse(names);
        BOOST_TEST(!failed && failed.error().code == csv::errc::allocation_failure);
        BOOST_TEST_EQ(names.accepted.allocations, n - 1);
        BOOST_TEST_EQ(names.accepted.live, 0u);
        verify(names);
        BOOST_TEST_EQ(names.accepted.live, 0u);
    }
#endif
}

void caller_storage_allocates_nothing() {
    // Without a header, an index in caller storage allocates nothing at all:
    // not even what a standard container allocates for itself when it is
    // constructed or moved (the MSVC STL's checked iterators allocate a proxy,
    // in noexcept constructors where a refusal ends the program), so a
    // resource that refuses every allocation serves, and nothing throws.
    auto const in = "h1,h2\r\na,\"b\"\"c\"\r\nd,e\r\n"sv;
    std::array<views::row_record, 3> rows;
    std::array<views::field_record, 6> fields;
    counting_resource every;
    {
        auto doc = csv::parse_view(in, rows, fields, csv::parse_options(), &every);
        BOOST_TEST(doc.has_value());
        views::document_view moved = std::move(*doc);
        BOOST_TEST(moved.rows()[1][1].equals("b\"c"));
        std::array<views::row_record, 1> other_rows;
        std::array<views::field_record, 1> other_fields;
        auto other = csv::parse_view("x"sv, other_rows, other_fields, csv::parse_options(), &every);
        BOOST_TEST(other.has_value());
        moved = std::move(*other);
        BOOST_TEST(moved.rows()[0][0].equals("x"));
        auto const few =
            csv::parse_view(in, std::span(rows).first(2), fields, csv::parse_options(), &every);
        BOOST_TEST(few.error().code == csv::errc::workspace_exhausted);
    }
    BOOST_TEST_EQ(every.allocations, 0u);
    auto refused =
        csv::parse_view(in, rows, fields, csv::parse_options(), std::pmr::null_memory_resource());
    BOOST_TEST(refused.has_value());
    views::document_view const kept = std::move(*refused);
    BOOST_TEST_EQ(kept.record_count(), 3u);
    BOOST_TEST(kept.rows()[2][0].equals("d"));
    // With a header, only the names allocate.
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    counting_resource names;
    BOOST_TEST(csv::parse_view(in, rows, fields, o, &names).has_value());
    BOOST_TEST(names.allocations > 0u);
}

void lifetime_across_moves() {
    auto const in = "a,b\r\nc,d"sv;
    auto doc = csv::parse_view(in);
    auto const row = doc->rows()[1];
    auto const range = doc->rows();
    views::document_view moved = std::move(*doc);
    BOOST_TEST(row[1].equals("d"));
    BOOST_TEST(range[0][0].equals("a"));
    BOOST_TEST(moved.rows()[0][1].equals("b"));
    views::document_view const constructed = std::move(moved);
    BOOST_TEST(constructed.rows()[1][0].equals("c"));

    // Move assignment between documents on different resources: the target
    // releases its own index and takes the source's storage with its
    // resource, so nothing is copied and rows taken from the source outlive
    // the source object.
    counting_resource first;
    counting_resource second;
    {
        auto target = csv::parse_view("x,y,z\r\n1,2,3\r\n"sv, csv::parse_options(), &first);
        BOOST_TEST(first.live > 0u);
        std::optional<views::row_view> kept;
        std::optional<views::row_range> kept_range;
        {
            auto source = csv::parse_view(in, csv::parse_options(), &second);
            kept = source->rows()[1];
            kept_range = source->rows();
            auto const live = second.live;
            auto const allocations = second.allocations;
            auto const matching = second.matching;
            *target = std::move(*source);
            BOOST_TEST_EQ(first.live, 0u);
            BOOST_TEST(second.is_bookkeeping(allocations, live, matching, 2));
            BOOST_TEST_EQ(source->record_count(), 0u);
        }
        BOOST_TEST(kept->at(0)->equals("c"));
        BOOST_TEST((*kept_range)[0][1].equals("b"));
        BOOST_TEST(target->rows()[1][1].equals("d"));
        BOOST_TEST(target->rows()[1][1].encoded_bytes().data() == in.data() + 7);
        BOOST_TEST_EQ(target->record_count(), 2u);
    }
    BOOST_TEST_EQ(second.live, 0u);
}

void failures_are_located() {
    auto const r = csv::parse_view("a,b\r\nc,d\r\n\"e"sv);
    BOOST_TEST(!r);
    BOOST_TEST(r.error().code == csv::errc::unterminated_quote);
    BOOST_TEST((r.error().where == csv::position{10, 2, 0}));
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    BOOST_TEST_THROWS((void)r.value(), boost::system::system_error);
#endif
    csv::parse_options o;
    o.limits.max_records = 1;
    BOOST_TEST(csv::parse_view("a\r\nb"sv, o).error().code == csv::errc::too_many_records);
}

/** A generic walk through the nodes: rows joined by '|', fields by ','. */
std::string walk(views::value_view const table) {
    std::string out;
    for (std::size_t r = 0; r < table.size(); ++r) {
        if (r != 0) {
            out += '|';
        }
        auto const row = *table.at(r);
        for (std::size_t f = 0; f < row.size(); ++f) {
            if (f != 0) {
                out += ',';
            }
            row.at(f)->try_as_field()->append_to(out);
        }
    }
    return out;
}

void generic_nodes() {
    auto const in = "\357\273\277h,\"q\"\"\"\r\na,b"sv;
    csv::parse_options o;
    o.dialect.bom = csv::bom_policy::strip;
    auto doc = csv::parse_view(in, o);
    BOOST_TEST(doc.has_value());
    auto const root = doc->root();
    BOOST_TEST(root.kind() == views::node_kind::table);
    BOOST_TEST(root.is_table());
    BOOST_TEST_EQ(root.size(), 2u);
    BOOST_TEST_EQ(walk(root), "h,q\"|a,b");
    // The table spans its records; the stripped mark is outside.
    BOOST_TEST_EQ(root.encoded_bytes(), in.substr(3));
    auto const row = *root.at(0);
    BOOST_TEST(row.is_row());
    BOOST_TEST_EQ(row.size(), 2u);
    BOOST_TEST_EQ(row.encoded_bytes(), "h,\"q\"\"\"\r\n");
    BOOST_TEST_EQ(row.try_as_row()->index(), 0u);
    auto const field = *row.at(1);
    BOOST_TEST(field.is_field());
    BOOST_TEST(field.kind() == views::node_kind::field);
    BOOST_TEST_EQ(field.size(), 0u);
    BOOST_TEST_EQ(field.encoded_bytes(), "\"q\"\"\"");
    BOOST_TEST_EQ(field.encoded_bytes().data(), in.data() + 5);
    BOOST_TEST(field.at(0).error() == csv::errc::type_mismatch);
    BOOST_TEST(root.at(2).error() == csv::errc::index_out_of_range);
    BOOST_TEST(row.at(2).error() == csv::errc::index_out_of_range);
    BOOST_TEST(root.try_as_row().error() == csv::errc::type_mismatch);
    BOOST_TEST(row.try_as_field().error() == csv::errc::type_mismatch);
    BOOST_TEST(field.try_as_table().error() == csv::errc::type_mismatch);
    BOOST_TEST_EQ(root.try_as_table()->size(), 2u);
    // An empty table has no records and no bytes.
    auto const empty = csv::parse_view(""sv);
    BOOST_TEST_EQ(empty->root().size(), 0u);
    BOOST_TEST(empty->root().encoded_bytes().empty());
    views::value_view const none;
    BOOST_TEST(none.is_table());
}

void byte_inputs() {
    std::vector<std::byte> bytes;
    for (char c : "x,y\r\n"sv) {
        bytes.push_back(static_cast<std::byte>(c));
    }
    auto doc = csv::parse_view(bytes);
    BOOST_TEST(doc && doc->rows()[0][1].equals("y"));
    std::span<std::byte const> const span(bytes);
    BOOST_TEST(csv::parse_view(span).has_value());
    // A string literal means its characters, without the final zero.
    auto literal = csv::parse_view("p,q");
    BOOST_TEST(literal && literal->rows()[0][1].encoded_bytes() == "q");
    // A universal character name keeps the source ASCII: MSVC reads a source without /utf-8 in
    // its code page, where the two bytes of U+00E9 would be two characters.
    std::u8string u8 = u8"\u00e9,z";
    BOOST_TEST(csv::parse_view(u8)->rows()[0][0].equals("\xC3\xA9"));
}

}  // namespace

int main() {
    exact_intervals();
    values_and_chunks();
    ranges_and_access();
    integers();
    memory_resources();
    header_allocation_failures();
    caller_storage_allocates_nothing();
    lifetime_across_moves();
    failures_are_located();
    byte_inputs();
    generic_nodes();
    return boost::report_errors();
}
