// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Shared test helpers: run one input through the push parser (with any
// chunking), the cursor and the views, and reduce each run to the same
// comparable outcome.

#ifndef WEBCPP_DATA_FORMATS_CSV_TEST_HARNESS_HPP
#define WEBCPP_DATA_FORMATS_CSV_TEST_HARNESS_HPP

#include <webcpp/data_formats/csv.hpp>

#include <boost/core/lightweight_test.hpp>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace test {

namespace csv = webcpp::data_formats::csv;
using boost::system::error_code;

/** The block one standard container allocates for itself; its size is 0 when there is none. */
struct container_bookkeeping {
    /** The size of the block, or 0. */
    std::size_t bytes = 0;
    /** The alignment of the block, or 0. */
    std::size_t alignment = 0;
};

/** What a standard container allocates for itself through its allocator,
    rebound, whatever it holds: the MSVC STL's checked iterators
    (_ITERATOR_DEBUG_LEVEL above 0, the default of a debug build) allocate a
    proxy for each container when it is constructed and when it is moved, in
    its noexcept constructors as well; the other standard libraries allocate
    nothing so. Measured once, on an empty std::pmr::vector, as the tests of
    webcpp::codecs do (libs/codecs/test/support/bookkeeping.hpp). */
inline container_bookkeeping const& bookkeeping() {
    /** A resource that records the first block asked of it. */
    class measuring final : public std::pmr::memory_resource {
    public:
        /** The first block asked for. */
        container_bookkeeping seen;

    private:
        void* do_allocate(std::size_t bytes, std::size_t alignment) override {
            if (seen.bytes == 0) {
                seen = container_bookkeeping{.bytes = bytes, .alignment = alignment};
            }
            return std::pmr::new_delete_resource()->allocate(bytes, alignment);
        }

        void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override {
            std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
        }

        [[nodiscard]] bool do_is_equal(
            std::pmr::memory_resource const& other) const noexcept override {
            return this == &other;
        }
    };

    static container_bookkeeping const measured = [] {
        measuring resource;
        {
            std::pmr::vector<int> const empty{&resource};
        }
        return resource.seen;
    }();
    return measured;
}

/** Count every block, including ordinary data the size of a proxy.
    Only a move of a known number of containers can discount proxies.
    A two-column permutation may have the same size and alignment.
*/
class counting_resource : public std::pmr::memory_resource {
    std::pmr::memory_resource* upstream_ = std::pmr::new_delete_resource();

public:
    /** All allocation calls. */
    std::size_t allocations{};
    /** All live bytes. */
    std::size_t live{};
    /** All allocated bytes. */
    std::size_t total{};
    /** Blocks with the measured size and alignment, including possible data. */
    std::size_t matching{};

    /** Whether a move added exactly one measured block per container.
        @param before_calls All calls before the move.
        @param before_live Live bytes before the move.
        @param before_matching Matching blocks before the move.
        @param containers Number of transferred containers.
        @return True if the move used only the expected bookkeeping.
    */
    [[nodiscard]] bool is_bookkeeping(std::size_t before_calls, std::size_t before_live,
                                      std::size_t before_matching, std::size_t containers) const {
        auto const& own = bookkeeping();
        auto const count = own.bytes == 0 ? 0 : containers;
        return allocations == before_calls + count && matching == before_matching + count &&
               live == before_live + (count * own.bytes);
    }

private:
    void* do_allocate(std::size_t n, std::size_t a) override {
        auto* const block = upstream_->allocate(n, a);
        ++allocations;
        live += n;
        total += n;
        auto const& own = bookkeeping();
        if (own.bytes != 0 && n == own.bytes && a == own.alignment) {
            ++matching;
        }
        return block;
    }

    void do_deallocate(void* p, std::size_t n, std::size_t a) override {
        live -= n;
        upstream_->deallocate(p, n, a);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& o) const noexcept override {
        return this == &o;
    }
};

/** One complete field as every reader can report it. */
struct field_out {
    std::string value;
    std::uint64_t begin{};
    std::uint64_t end{};
    std::uint64_t escapes{};
    bool quoted{};
    bool operator==(field_out const&) const = default;
};

/** One record. Row offsets and terminators come from the cursor and the views. */
struct row_out {
    std::vector<field_out> fields;
    bool operator==(row_out const&) const = default;
};

/** The reduced result of reading a table. */
struct outcome {
    std::vector<row_out> rows;
    error_code ec;
    csv::position where{};
    bool operator==(outcome const&) const = default;
};

inline std::ostream& operator<<(std::ostream& os, outcome const& o) {
    os << "{";
    for (auto const& r : o.rows) {
        os << "[";
        for (auto const& f : r.fields) {
            os << "<" << f.value << ">@" << f.begin << "-" << f.end << (f.quoted ? "q" : "") << " ";
        }
        os << "]";
    }
    if (o.ec) {
        os << " error " << o.ec.message() << " at " << o.where.offset << " row " << o.where.row
           << " field " << o.where.field;
    }
    return os << "}";
}

/** A handler that records the outcome and checks piece accounting. */
struct collector {
    outcome out;
    std::string pending;
    std::size_t pieces{};
    bool table_begun{};
    bool table_ended{};
    bool consistent = true;

    bool on_table_begin(error_code& /*unused*/) {
        consistent = consistent && !table_begun;
        table_begun = true;
        return true;
    }

    bool on_table_end(std::uint64_t n, error_code& /*unused*/) {
        consistent = consistent && n == out.rows.size();
        table_ended = true;
        return true;
    }

    bool on_row_begin(std::uint64_t i, error_code& /*unused*/) {
        consistent = consistent && i == out.rows.size();
        out.rows.emplace_back();
        return true;
    }

    bool on_row_end(std::uint64_t i, std::uint64_t n, error_code& /*unused*/) {
        consistent = consistent && i + 1 == out.rows.size() && n == out.rows.back().fields.size();
        return true;
    }

    bool on_field_part(std::string_view s, std::uint64_t n, error_code& /*unused*/) {
        consistent = consistent && !s.empty();
        pending.append(s);
        consistent = consistent && n == pending.size();
        ++pieces;
        return true;
    }

    bool on_field(std::string_view s, std::uint64_t n, error_code& /*unused*/) {
        pending.append(s);
        consistent = consistent && n == pending.size();
        out.rows.back().fields.push_back(
            {.value = pending, .begin = 0, .end = 0, .escapes = 0, .quoted = false});
        pending.clear();
        return true;
    }

    bool on_field_end(csv::field_info const& f, error_code& /*unused*/) {
        auto& last = out.rows.back().fields.back();
        consistent = consistent && f.field + 1 == out.rows.back().fields.size() &&
                     f.row + 1 == out.rows.size();
        last.begin = f.begin;
        last.end = f.end;
        last.escapes = f.escapes;
        last.quoted = f.quoted;
        return true;
    }
};

/** Feed input to a parser in chunks that end at the given split points, with an
    empty write before each chunk, then report the outcome. */
inline outcome parse_chunks(std::string_view input, std::vector<std::size_t> const& splits,
                            csv::parse_options const& options = csv::parse_options(),
                            bool empty_writes = false) {
    csv::basic_parser<collector> p(options);
    error_code ec;
    std::size_t at = 0;
    auto const feed = [&](std::size_t end, bool more) {
        if (empty_writes) {
            auto const n = p.write_some(true, input.data() + at, 0, ec);
            BOOST_TEST_EQ(n, 0u);
            if (ec) {
                return false;
            }
        }
        auto const n = p.write_some(more, input.data() + at, end - at, ec);
        if (ec) {
            return false;
        }
        BOOST_TEST_EQ(n, end - at);
        at = end;
        return true;
    };
    bool ok = true;
    for (auto const s : splits) {
        if (ok && s > at && s < input.size()) {
            ok = feed(s, true);
        }
    }
    if (ok) {
        feed(input.size(), false);
    }
    auto out = p.handler().out;
    BOOST_TEST(p.handler().consistent);
    if (ec) {
        out.ec = ec;
        out.where = p.location();
        // A failed table keeps the records completed so far; the harness
        // compares failures by their code and position only.
        out.rows.clear();
    } else {
        BOOST_TEST(p.done());
        BOOST_TEST(p.handler().table_ended);
    }
    return out;
}

/** Parse in one write. */
inline outcome parse_whole(std::string_view input,
                           csv::parse_options const& options = csv::parse_options()) {
    return parse_chunks(input, {}, options);
}

/** Parse one byte per write, with empty writes between them. */
inline outcome parse_bytes(std::string_view input,
                           csv::parse_options const& options = csv::parse_options()) {
    std::vector<std::size_t> splits;
    for (std::size_t i = 1; i < input.size(); ++i) {
        splits.push_back(i);
    }
    return parse_chunks(input, splits, options, true);
}

/** Read with the cursor, joining pieces and checking them against field(). */
inline outcome parse_cursor(std::string_view input,
                            csv::parse_options const& options = csv::parse_options()) {
    outcome out;
    error_code ec;
    csv::cursor c(input, ec, options);
    std::string pending;
    while (!ec && !c.done()) {
        auto const& e = c.current();
        switch (e.kind) {
            case csv::event_kind::row_begin: out.rows.emplace_back(); break;
            case csv::event_kind::field_part: pending.append(e.data); break;
            case csv::event_kind::field_end: {
                pending.append(e.data);
                auto const f = c.field();
                std::string joined;
                f.append_to(joined);
                BOOST_TEST_EQ(joined, pending);
                BOOST_TEST_EQ(f.encoded_bytes(), input.substr(e.offset, e.end - e.offset));
                BOOST_TEST_EQ(f.size(), e.size);
                out.rows.back().fields.push_back({
                    .value = pending,
                    .begin = e.offset,
                    .end = e.end,
                    .escapes = e.escapes,
                    .quoted = e.quoted,
                });
                pending.clear();
                break;
            }
            default: break;
        }
        c.next(ec);
    }
    if (ec) {
        BOOST_TEST(c.done());
        out.ec = ec;
        out.where = c.location();
        out.rows.clear();
        error_code again;
        c.next(again);
        BOOST_TEST_EQ(again, ec);
    }
    return out;
}

/** Read with the views and check every field accessor against the others. */
inline outcome parse_index(std::string_view input,
                           csv::parse_options const& options = csv::parse_options()) {
    outcome out;
    auto doc = csv::parse_view(input, options);
    if (!doc) {
        out.ec = doc.error().code;
        out.where = doc.error().where;
        return out;
    }
    std::vector<char> scratch;
    for (auto const row : doc->records()) {
        out.rows.emplace_back();
        BOOST_TEST(row.size() >= 1u);
        for (auto const f : row) {
            std::string chunks;
            for (auto const piece : f.chunks()) {
                BOOST_TEST(!piece.empty());
                chunks.append(piece);
            }
            scratch.assign(f.size(), '\0');
            auto v = f.value(scratch);
            BOOST_TEST(v.has_value());
            if (v) {
                BOOST_TEST_EQ(*v, chunks);
            }
            BOOST_TEST(f.equals(chunks));
            BOOST_TEST_EQ(f.size(), chunks.size());
            if (auto c = f.contiguous()) {
                BOOST_TEST_EQ(*c, chunks);
            } else {
                BOOST_TEST(f.escapes() > 0u);
            }
            out.rows.back().fields.push_back({
                .value = chunks,
                .begin = f.offset(),
                .end = f.offset() + f.encoded_bytes().size(),
                .escapes = f.escapes(),
                .quoted = f.is_quoted(),
            });
        }
    }
    return out;
}

/** Check that every reader agrees and return their common outcome. */
inline outcome read_all(std::string_view input,
                        csv::parse_options const& options = csv::parse_options()) {
    auto const whole = parse_whole(input, options);
    auto const bytes = parse_bytes(input, options);
    auto const pulled = parse_cursor(input, options);
    auto const indexed = parse_index(input, options);
    BOOST_TEST_EQ(whole, bytes);
    BOOST_TEST_EQ(whole, pulled);
    BOOST_TEST_EQ(whole, indexed);
    return whole;
}

/** The logical values of an outcome. */
inline std::vector<std::vector<std::string>> values(outcome const& o) {
    std::vector<std::vector<std::string>> v;
    for (auto const& r : o.rows) {
        v.emplace_back();
        for (auto const& f : r.fields) {
            v.back().push_back(f.value);
        }
    }
    return v;
}

using table = std::vector<std::vector<std::string>>;

/** Encode a table with an encoder over a string. */
inline std::string encode(table const& t, csv::encode_options const& options, error_code& ec) {
    std::string out;
    csv::string_sink sink(out);
    csv::encoder e(sink, options);
    auto r = e.begin_table();
    for (auto const& row : t) {
        if (r) {
            r = e.begin_row();
        }
        for (auto const& f : row) {
            if (r) {
                r = e.field(f);
            }
        }
        if (r) {
            r = e.end_row();
        }
    }
    if (r) {
        r = e.end_table();
    }
    ec = r ? error_code{} : r.error();
    return out;
}

}  // namespace test

#endif  // WEBCPP_DATA_FORMATS_CSV_TEST_HARNESS_HPP
