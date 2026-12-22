// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The push parser under every fragmentation: all 2^15 partitions of F1, all
// single and double splits of F2, all two-way splits of every truncation of
// every small fixture, one-byte and empty writes, completion, reset, sticky
// and explicit failures, and handler failures.

#include "harness.hpp"

#include <cstdint>
#include <functional>
#include <memory_resource>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace csv = webcpp::data_formats::csv;
using boost::system::error_code;
using namespace std::string_view_literals;

namespace {

csv::parse_options header() {
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    return o;
}

/** Every partition of the input into nonempty chunks, as a bit mask of split points. */
void all_partitions(std::string_view in, csv::parse_options const& o) {
    auto const want = test::read_all(in, o);
    std::size_t const points = in.size() - 1;
    std::size_t failures = 0;
    for (std::uint32_t mask = 0; mask < (1u << points); ++mask) {
        std::vector<std::size_t> splits;
        for (std::size_t i = 0; i < points; ++i) {
            if ((mask & (1u << i)) != 0u) {
                splits.push_back(i + 1);
            }
        }
        if (test::parse_chunks(in, splits, o, (mask & 1u) != 0) != want) {
            ++failures;
        }
    }
    BOOST_TEST_EQ(failures, 0u);
}

void f1_partitions() {
    all_partitions("a,\"b,b\",\"c\"\"d\"\r\n", {});
    csv::parse_options lf;
    lf.dialect.breaks = csv::line_breaks::crlf_or_lf;
    all_partitions("a,\"b,b\",\"c\"\"d\"\n", lf);
}

void f2_splits() {
    auto const in = "name,length\r\ndemo,42\r\n"sv;
    auto const want = test::read_all(in, header());
    BOOST_TEST(!want.ec);
    for (std::size_t i = 1; i < in.size(); ++i) {
        BOOST_TEST_EQ(test::parse_chunks(in, {i}, header()), want);
        for (std::size_t j = i + 1; j < in.size(); ++j) {
            BOOST_TEST_EQ(test::parse_chunks(in, {i, j}, header()), want);
        }
    }
    BOOST_TEST_EQ(test::parse_bytes(in, header()), want);
}

/** Small fixtures, valid and invalid, under the dialects that read them. */
struct fixture {
    std::string_view input;
    csv::parse_options options;
};

std::vector<fixture> fixtures() {
    csv::parse_options lf;
    csv::parse_options strip;
    csv::parse_options keep;
    csv::parse_options skip;
    csv::parse_options one;
    csv::parse_options terminal;
    csv::parse_options ragged;
    csv::parse_options controls;
    csv::parse_options none;
    csv::parse_options required;
    lf.dialect.breaks = csv::line_breaks::crlf_or_lf;
    strip.dialect.bom = csv::bom_policy::strip;
    keep.dialect.bom = csv::bom_policy::accept;
    skip.dialect.blanks = csv::blank_lines::skip;
    one.dialect.empty = csv::empty_input::one_empty_field;
    terminal.dialect.terminal = csv::terminal_empty::reject;
    ragged.dialect.ragged = csv::ragged_rows::allow;
    controls.dialect.text = csv::text_validation::utf8_controls;
    none.dialect.text = csv::text_validation::none;
    required.dialect.last = csv::final_break::required;
    csv::parse_options small;
    small.limits.max_field_bytes = 4;
    small.limits.max_record_bytes = 9;
    small.limits.max_input_bytes = 20;
    auto names = header();
    names.limits.max_header_bytes = 5;
    return {
        {.input = "a,\"b,b\",\"c\"\"d\"\r\n", .options = {}},
        {.input = "name,length\r\ndemo,42\r\n", .options = header()},
        {.input = "aaa,bbb,ccc\r\nzzz,yyy,xxx", .options = {}},
        {.input = "\"aaa\",\"b\r\nbb\",\"ccc\"\r\nzzz,yyy,xxx", .options = {}},
        {.input = "\"\"\"\",\"\",\"x\"\"\"\"y\"\r\n\"\"\"\",\"\",\"\"", .options = {}},
        {.input = "a\r\n\r\n", .options = {}},
        {.input = "\r\n\r\na\r\n\r\n", .options = skip},
        {.input = "a\nb\r\nc\n", .options = lf},
        {.input = "a\nb", .options = {}},
        {.input = "a\rb", .options = {}},
        {.input = "a\"b", .options = {}},
        {.input = "\"a\" ", .options = {}},
        {.input = "\"a\nb\"", .options = {}},
        {.input = "a, b\tc", .options = controls},
        {.input = "a\tb", .options = {}},
        {.input = "\357\273\277a,\xE2\x82\xAC\r\n", .options = strip},
        {.input = "\357\273\277a", .options = {}},
        {.input = "\357\273\277a", .options = keep},
        {.input = "\xEF\xBB\x80,\xEF\xBC\x81", .options = strip},
        {.input = "\xF0\x9F\x98\x80,\xC3\xA9\r\n", .options = {}},
        {.input = "\xE0\x80\x80", .options = {}},
        {.input = "\xC3\xFF,\x01", .options = none},
        {.input = "", .options = one},
        {.input = "a,b,\r\n", .options = terminal},
        {.input = "a,b\r\nc\r\nd,e,f", .options = ragged},
        {.input = "a,b\r\nc", .options = {}},
        {.input = "h,h\r\n1,2\r\n", .options = header()},
        {.input = "ab,\"c\"\"d\"\r\n", .options = names},
        {.input = "abcd,ef\r\n\"abc\"\r\n\"a\"\"b\"", .options = small},
        {.input = "a\r\nb", .options = required},
    };
}

void truncations_and_splits() {
    for (auto const& f : fixtures()) {
        for (std::size_t l = 0; l <= f.input.size(); ++l) {
            auto const prefix = f.input.substr(0, l);
            auto const want = test::read_all(prefix, f.options);
            for (std::size_t k = 1; k < prefix.size(); ++k) {
                BOOST_TEST_EQ(test::parse_chunks(prefix, {k}, f.options, k % 2 == 0), want);
            }
        }
    }
}

/** A collector that keeps the piece boundaries. */
struct pieces {
    std::vector<std::string> parts;

    static bool on_table_begin(error_code& /*unused*/) { return true; }

    static bool on_table_end(std::uint64_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_row_begin(std::uint64_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_row_end(std::uint64_t /*unused*/, std::uint64_t /*unused*/,
                           error_code& /*unused*/) {
        return true;
    }

    bool on_field_part(std::string_view s, std::uint64_t /*unused*/, error_code& /*unused*/) {
        parts.emplace_back(s);
        return true;
    }

    bool on_field(std::string_view s, std::uint64_t /*unused*/, error_code& /*unused*/) {
        parts.emplace_back(s);
        parts.emplace_back("|");
        return true;
    }
};

void piece_boundaries() {
    auto const in = "a,\"b,b\",\"c\"\"d\"\r\n"sv;
    auto const run = [&](std::size_t k) {
        csv::basic_parser<pieces> p({});
        error_code ec;
        p.write_some(true, in.substr(0, k), ec);
        p.write_some(false, in.substr(k), ec);
        BOOST_TEST(!ec);
        return p.handler().parts;
    };
    using v = std::vector<std::string>;
    // Whole input: a doubled quote ends a piece; the second quote starts the next.
    BOOST_TEST((run(in.size()) == v{"a", "|", "b,b", "|", "c", "\"d", "|"}));
    // Between the doubled quotes.
    BOOST_TEST((run(11) == v{"a", "|", "b,b", "|", "c", "\"d", "|"}));
    // After the doubled quotes: the chunk end also ends a piece.
    BOOST_TEST((run(12) == v{"a", "|", "b,b", "|", "c", "\"", "d", "|"}));
    // Inside a field and between CR and LF.
    BOOST_TEST((run(4) == v{"a", "|", "b", ",b", "|", "c", "\"d", "|"}));
    BOOST_TEST((run(15) == v{"a", "|", "b,b", "|", "c", "\"d", "|"}));
}

struct counting {
    std::size_t events{};
    bool fail_at_field{};
    bool fail_with_code{};

    bool on_table_begin(error_code& /*unused*/) { return ++events, true; }

    bool on_table_end(std::uint64_t /*unused*/, error_code& /*unused*/) { return ++events, true; }

    bool on_row_begin(std::uint64_t /*unused*/, error_code& /*unused*/) { return ++events, true; }

    bool on_row_end(std::uint64_t /*unused*/, std::uint64_t /*unused*/, error_code& /*unused*/) {
        return ++events, true;
    }

    bool on_field_part(std::string_view /*unused*/, std::uint64_t /*unused*/,
                       error_code& /*unused*/) {
        return ++events, true;
    }

    bool on_field(std::string_view s, std::uint64_t /*unused*/, error_code& ec) {
        ++events;
        if (s == "stop") {
            if (fail_with_code) {
                ec = std::make_error_code(std::errc::operation_canceled);
            }
            return !fail_at_field;
        }
        return true;
    }
};

void lifecycle() {
    auto const in = "a,b\r\nc,d\r\n"sv;
    csv::basic_parser<counting> p({});
    error_code ec;
    BOOST_TEST(!p.done());
    BOOST_TEST_EQ(p.write_some(true, in.data(), in.size(), ec), in.size());
    BOOST_TEST(!ec);
    BOOST_TEST(!p.done());
    BOOST_TEST_EQ(p.write_some(false, nullptr, 0, ec), 0u);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(p.handler().events, 10u);
    // A completed table consumes nothing more and leaves the suffix to the caller.
    BOOST_TEST_EQ(p.write_some(false, "x,y", 3, ec), 0u);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    // Reset starts a new table with the same handler.
    p.reset();
    BOOST_TEST(!p.done());
    BOOST_TEST_EQ(p.write_some(false, "x,y", 3, ec), 3u);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(p.handler().events, 16u);
    // The standard error code overload.
    p.reset();
    std::error_code sec;
    BOOST_TEST_EQ(p.write_some(false, "a\"", 2, sec), 1u);
    BOOST_TEST(sec);
}

void no_header_allocates_nothing() {
    // The recognizer allocates only header names, and constructs their
    // storage with the first one: without a header nothing is allocated at
    // all, not even what a standard container allocates for itself (the MSVC
    // STL's checked iterators allocate a proxy, in noexcept constructors
    // where a refusal ends the program), so a resource that refuses every
    // allocation serves.
    auto const in = "a,\"b\"\"c\"\r\nd,e\r\n"sv;
    test::counting_resource every;
    std::pmr::memory_resource* const resource = &every;
    {
        csv::basic_parser<counting> p(csv::parse_options(), resource);
        error_code ec;
        BOOST_TEST_EQ(p.write_some(true, in.substr(0, 5), ec), 5u);
        BOOST_TEST_EQ(p.write_some(false, in.substr(5), ec), in.size() - 5);
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
        BOOST_TEST_EQ(p.handler().events, 11u);
        p.reset();
        BOOST_TEST_EQ(p.write_some(false, "x", 1, ec), 1u);
        BOOST_TEST(p.done());
    }
    BOOST_TEST_EQ(every.allocations, 0u);
    csv::basic_parser<counting> refused(csv::parse_options(), std::pmr::null_memory_resource());
    error_code ec;
    BOOST_TEST_EQ(refused.write_some(false, in.data(), in.size(), ec), in.size());
    BOOST_TEST(!ec);
    BOOST_TEST(refused.done());
    BOOST_TEST_EQ(refused.handler().events, 11u);
    BOOST_TEST_EQ(refused.header_size(), 0u);
    // With a header, the names allocate from the resource.
    csv::basic_parser<counting> named(header(), resource);
    BOOST_TEST_EQ(named.write_some(false, in.data(), in.size(), ec), in.size());
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(named.header_size(), 2u);
    BOOST_TEST(every.allocations > 0u);
}

void sticky_failures() {
    csv::basic_parser<counting> p({});
    error_code ec;
    BOOST_TEST_EQ(p.write_some(true, "a,\"b\" ", 6, ec), 5u);
    BOOST_TEST(ec == csv::errc::unexpected_after_quote);
    BOOST_TEST_EQ(p.location().offset, 5u);
    BOOST_TEST_EQ(p.location().field, 1u);
    error_code again;
    BOOST_TEST_EQ(p.write_some(false, "c", 1, again), 0u);
    BOOST_TEST(again == csv::errc::unexpected_after_quote);
    BOOST_TEST(p.last_error() == csv::errc::unexpected_after_quote);
    BOOST_TEST(!p.done());
    p.reset();
    BOOST_TEST(!p.last_error());
    BOOST_TEST_EQ(p.write_some(false, "a", 1, ec), 1u);
    BOOST_TEST(!ec);
    // Explicit failures.
    p.reset();
    p.fail(std::make_error_code(std::errc::io_error));
    BOOST_TEST_EQ(p.write_some(false, "a", 1, ec), 0u);
    BOOST_TEST(ec == std::errc::io_error);
    p.reset();
    p.fail({});
    BOOST_TEST_EQ(p.write_some(false, "a", 1, ec), 0u);
    BOOST_TEST(ec == csv::errc::handler_error);
}

void handler_failures() {
    {
        csv::basic_parser<counting> p({});
        p.handler().fail_at_field = true;
        error_code ec;
        BOOST_TEST_EQ(p.write_some(false, "a,stop,b", 8, ec), 7u);
        BOOST_TEST(ec == csv::errc::handler_error);
        BOOST_TEST_EQ(p.handler().events, 4u);
        BOOST_TEST_EQ(p.write_some(false, "x", 1, ec), 0u);
        BOOST_TEST(ec == csv::errc::handler_error);
    }
    {
        csv::basic_parser<counting> p({});
        p.handler().fail_with_code = true;
        error_code ec;
        p.write_some(false, "stop", 4, ec);
        BOOST_TEST(ec == std::errc::operation_canceled);
    }
}

struct names {
    std::vector<std::string> seen;
    std::function<void(std::vector<std::string>&)> read_header;

    static bool on_table_begin(error_code& /*unused*/) { return true; }

    static bool on_table_end(std::uint64_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_row_begin(std::uint64_t /*unused*/, error_code& /*unused*/) { return true; }

    bool on_row_end(std::uint64_t row, std::uint64_t /*unused*/, error_code& /*unused*/) {
        if (row == 0) {
            read_header(seen);
        }
        return true;
    }

    static bool on_field_part(std::string_view /*unused*/, std::uint64_t /*unused*/,
                              error_code& /*unused*/) {
        return true;
    }

    static bool on_field(std::string_view /*unused*/, std::uint64_t /*unused*/,
                         error_code& /*unused*/) {
        return true;
    }
};

void header_names() {
    auto const in = "\"na\"\"me\",len\r\n1,2\r\n"sv;
    for (std::size_t k = 1; k < in.size(); ++k) {
        csv::basic_parser<names> p(header());
        p.handler().read_header = [&p](std::vector<std::string>& out) {
            for (std::size_t i = 0; i < p.header_size(); ++i) {
                out.emplace_back(p.header_name(i));
            }
        };
        error_code ec;
        p.write_some(true, in.substr(0, k), ec);
        p.write_some(false, in.substr(k), ec);
        BOOST_TEST(!ec);
        BOOST_TEST((p.handler().seen == std::vector<std::string>{"na\"me", "len"}));
        BOOST_TEST_EQ(p.header_size(), 2u);
    }
}

}  // namespace

int main() {
    f1_partitions();
    f2_splits();
    truncations_and_splits();
    piece_boundaries();
    lifecycle();
    no_header_allocates_nothing();
    sticky_failures();
    handler_failures();
    header_names();
    return boost::report_errors();
}
