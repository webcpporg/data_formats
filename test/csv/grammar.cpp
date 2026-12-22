// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Normative coverage: the RFC 4180 grammar and examples, the fixtures of the
// specification checklist (F1, F2, X-01 to X-37), every dialect choice, every
// budget, and malformed input with its error and position. Each input goes
// through the push parser in one write and one byte per write, the cursor
// and the views, which must agree.

#include "harness.hpp"

#include <iostream>
#include <string>
#include <string_view>

namespace csv = webcpp::data_formats::csv;
using boost::system::error_code;
using namespace std::string_literals;
using namespace std::string_view_literals;
using test::table;

namespace {

void accept(std::string_view in, table const& want, csv::parse_options const& o = {}) {
    auto const r = test::read_all(in, o);
    if (r.ec || test::values(r) != want) {
        BOOST_ERROR("unexpected outcome");
        std::cerr << "  input: " << std::string(in) << "\n  got: " << r << "\n";
    }
}

void reject(std::string_view in, csv::errc code, std::uint64_t offset,
            csv::parse_options const& o = {}) {
    auto const r = test::read_all(in, o);
    if (r.ec != csv::make_error_code(code) || r.where.offset != offset) {
        BOOST_ERROR("unexpected failure");
        std::cerr << "  input: " << std::string(in)
                  << "\n  want: " << csv::make_error_code(code).message() << " at " << offset
                  << "\n  got: " << r << "\n";
    }
}

csv::position failure_at(std::string_view in, csv::parse_options const& o = {}) {
    return test::read_all(in, o).where;
}

csv::parse_options header() {
    csv::parse_options o;
    o.dialect.header = csv::header_row::present;
    return o;
}

csv::parse_options lf() {
    csv::parse_options o;
    o.dialect.breaks = csv::line_breaks::crlf_or_lf;
    return o;
}

// F1: a,"b,b","c""d" CRLF (spec-csv section 10).
void fixture_f1() {
    auto const in = "a,\"b,b\",\"c\"\"d\"\r\n"sv;
    BOOST_TEST_EQ(in.size(), 16u);
    auto const r = test::read_all(in);
    BOOST_TEST(!r.ec);
    BOOST_TEST(test::values(r) == (table{{"a", "b,b", "c\"d"}}));
    BOOST_TEST_EQ(r.rows.size(), 1u);
    if (r.rows.size() == 1 && r.rows[0].fields.size() == 3) {
        auto const& f = r.rows[0].fields;
        BOOST_TEST((f[0] == test::field_out{"a", 0, 1, 0, false}));
        BOOST_TEST((f[1] == test::field_out{"b,b", 2, 7, 0, true}));
        BOOST_TEST((f[2] == test::field_out{"c\"d", 8, 14, 1, true}));
    }
    // The raw slices and the record slices of the index.
    auto doc = csv::parse_view(in);
    BOOST_TEST(doc.has_value());
    if (doc) {
        auto const row = doc->rows()[0];
        BOOST_TEST_EQ(row[0].encoded_bytes(), "a");
        BOOST_TEST_EQ(row[1].encoded_bytes(), "\"b,b\"");
        BOOST_TEST_EQ(row[2].encoded_bytes(), "\"c\"\"d\"");
        BOOST_TEST_EQ(row[1].contiguous().value_or("?"), "b,b");
        BOOST_TEST(!row[2].contiguous());
        BOOST_TEST_EQ(row.encoded_bytes(), in.substr(0, 14));
        BOOST_TEST_EQ(row.terminated_bytes(), in);
        BOOST_TEST(row.terminator() == csv::terminator::crlf);
        std::vector<std::string_view> pieces;
        for (auto const piece : row[2].chunks()) {
            pieces.push_back(piece);
        }
        BOOST_TEST((pieces == std::vector<std::string_view>{"c", "\"d"}));
        BOOST_TEST_EQ(pieces[1].data(), in.data() + 11);
    }
    // Truncations (spec-csv 10.5): L bytes, then the end of input.
    table const f1{{"a", "b,b", "c\"d"}};
    accept(in.substr(0, 0), {});
    accept(in.substr(0, 1), {{"a"}});
    accept(in.substr(0, 2), {{"a", ""}});
    for (std::size_t l = 3; l <= 6; ++l) {
        reject(in.substr(0, l), csv::errc::unterminated_quote, 2);
    }
    accept(in.substr(0, 7), {{"a", "b,b"}});
    accept(in.substr(0, 8), {{"a", "b,b", ""}});
    for (std::size_t const l : {9u, 10u, 12u, 13u}) {
        reject(in.substr(0, l), csv::errc::unterminated_quote, 8);
    }
    accept(in.substr(0, 11), {{"a", "b,b", "c"}});
    accept(in.substr(0, 14), f1);
    reject(in.substr(0, 15), csv::errc::bare_cr, 14);
    accept(in, f1);
    // The same with LF compatibility and an LF terminator.
    auto const lf_in = "a,\"b,b\",\"c\"\"d\"\n"sv;
    accept(lf_in, f1, lf());
    reject(lf_in, csv::errc::bare_lf, 14);
}

// F2: name,length CRLF demo,42 CRLF (spec-csv section 11).
void fixture_f2() {
    auto const in = "name,length\r\ndemo,42\r\n"sv;
    accept(in, {{"name", "length"}, {"demo", "42"}}, header());
    accept(in, {{"name", "length"}, {"demo", "42"}});
    auto doc = csv::parse_view(in, header());
    BOOST_TEST(doc.has_value());
    if (doc) {
        BOOST_TEST(doc->has_header());
        BOOST_TEST_EQ(doc->record_count(), 2u);
        BOOST_TEST_EQ(doc->rows().size(), 1u);
        BOOST_TEST_EQ(doc->header()->encoded_bytes(), "name,length");
        BOOST_TEST_EQ(doc->column("length").value_or(9), 1u);
        BOOST_TEST(!doc->column("size"));
        auto const r = doc->rows()[0];
        BOOST_TEST_EQ(r.encoded_bytes(), "demo,42");
        BOOST_TEST_EQ(r.offset(), 13u);
        BOOST_TEST_EQ(*r[1].try_to_integer<std::uint64_t>(), 42u);
        BOOST_TEST(r[0].try_to_integer<std::uint64_t>().error() == csv::errc::type_mismatch);
    }
    // Truncations (spec-csv 11.5), raw level, header present.
    reject(in.substr(0, 0), csv::errc::missing_header, 0, header());
    accept(in.substr(0, 1), {{"n"}}, header());
    accept(in.substr(0, 4), {{"name"}}, header());
    accept(in.substr(0, 5), {{"name", ""}}, header());
    accept(in.substr(0, 8), {{"name", "len"}}, header());
    accept(in.substr(0, 11), {{"name", "length"}}, header());
    reject(in.substr(0, 12), csv::errc::bare_cr, 11, header());
    accept(in.substr(0, 13), {{"name", "length"}}, header());
    for (std::size_t l = 14; l <= 17; ++l) {
        reject(in.substr(0, l), csv::errc::field_count_mismatch, l, header());
        auto const at = failure_at(in.substr(0, l), header());
        BOOST_TEST_EQ(at.row, 1u);
        BOOST_TEST_EQ(at.field, 1u);
    }
    accept(in.substr(0, 18), {{"name", "length"}, {"demo", ""}}, header());
    accept(in.substr(0, 19), {{"name", "length"}, {"demo", "4"}}, header());
    accept(in.substr(0, 20), {{"name", "length"}, {"demo", "42"}}, header());
    reject(in.substr(0, 21), csv::errc::bare_cr, 20, header());
}

// RFC 4180 section 2 examples and grammar rules.
void rfc_examples() {
    accept("aaa,bbb,ccc\r\nzzz,yyy,xxx\r\n", {{"aaa", "bbb", "ccc"}, {"zzz", "yyy", "xxx"}});
    accept("aaa,bbb,ccc\r\nzzz,yyy,xxx", {{"aaa", "bbb", "ccc"}, {"zzz", "yyy", "xxx"}});
    // The header example repeats its names: refused by default, admitted on request.
    auto const named = "field_name,field_name,field_name\r\naaa,bbb,ccc\r\nzzz,yyy,xxx\r\n"sv;
    reject(named, csv::errc::duplicate_header, 11, header());
    BOOST_TEST_EQ(failure_at(named, header()).field, 1u);
    auto allow = header();
    allow.dialect.duplicates = csv::duplicate_headers::allow;
    accept(
        named,
        {{"field_name", "field_name", "field_name"}, {"aaa", "bbb", "ccc"}, {"zzz", "yyy", "xxx"}},
        allow);
    accept("aaa,bbb,ccc", {{"aaa", "bbb", "ccc"}});
    accept("\"aaa\",\"bbb\",\"ccc\"\r\nzzz,yyy,xxx",
           {{"aaa", "bbb", "ccc"}, {"zzz", "yyy", "xxx"}});
    accept("\"aaa\",\"b\r\nbb\",\"ccc\"\r\nzzz,yyy,xxx",
           {{"aaa", "b\r\nbb", "ccc"}, {"zzz", "yyy", "xxx"}});
    accept(R"("aaa","b""bb","ccc")", {{"aaa", "b\"bb", "ccc"}});
}

// spec-csv section 12, X-01 to X-37.
void conformance_fixtures() {
    accept("", {});                                               // X-01
    accept("\r\n", {{""}});                                       // X-02
    accept("a", {{"a"}});                                         // X-03
    accept("a\r\n", {{"a"}});                                     // X-04
    accept("a\r\n\r\n", {{"a"}, {""}});                           // X-05
    accept("a,", {{"a", ""}});                                    // X-06
    accept(",", {{"", ""}});                                      // X-07
    accept("\"\"", {{""}});                                       // X-08
    accept(R"("""")", {{"\""}});                                  // X-09
    accept(R"("aaa","b""bb","ccc")", {{"aaa", "b\"bb", "ccc"}});  // X-10
    accept("\"aaa\",\"b\r\nbb\",\"ccc\"\r\nzzz,yyy,xxx",
           {{"aaa", "b\r\nbb", "ccc"}, {"zzz", "yyy", "xxx"}});  // X-11
    accept("\"a\nb\"", {{"a\nb"}});                              // X-12
    accept("\"a\rb\"", {{"a\rb"}});                              // X-13
    reject("a\nb", csv::errc::bare_lf, 1);                       // X-14
    accept("a\nb", {{"a"}, {"b"}}, lf());
    reject("a\rb", csv::errc::bare_cr, 1);  // X-15
    reject("a\rb", csv::errc::bare_cr, 1, lf());
    reject("a\"b", csv::errc::quote_in_unquoted_field, 1);    // X-16
    reject(" \"a\"", csv::errc::quote_in_unquoted_field, 1);  // X-17
    reject("\"a\" ", csv::errc::unexpected_after_quote, 3);   // X-18
    reject("\"a\"b", csv::errc::unexpected_after_quote, 3);   // X-19
    reject("\"a", csv::errc::unterminated_quote, 0);          // X-20
    accept("a, b", {{"a", " b"}});                            // X-21
    reject("a\tb", csv::errc::control_character, 1);          // X-22
    auto controls = csv::parse_options{};
    controls.dialect.text = csv::text_validation::utf8_controls;
    accept("a\tb", {{"a\tb"}}, controls);
    accept("\xC3\xA9", {{"\xC3\xA9"}});           // X-23
    reject("\xC3", csv::errc::invalid_utf8, 1);   // X-24
    reject("\xC3,", csv::errc::invalid_utf8, 1);  // X-25
    auto strip = csv::parse_options{};
    strip.dialect.bom = csv::bom_policy::strip;
    auto keep = csv::parse_options{};
    keep.dialect.bom = csv::bom_policy::accept;
    reject("\357\273\277a", csv::errc::unexpected_bom, 0);  // X-26
    accept("\357\273\277a", {{"a"}}, strip);
    accept("\357\273\277a", {{"\357\273\277a"}}, keep);
    reject("\xEF\xBB\xBF\"a\"", csv::errc::unexpected_bom, 0);  // X-27
    accept("\xEF\xBB\xBF\"a\"", {{"a"}}, strip);
    reject("\xEF\xBB\xBF\"a\"", csv::errc::quote_in_unquoted_field, 3, keep);
    accept("\xEF\xBC\x81", {{"\xEF\xBC\x81"}});  // X-28
    accept("\xEF\xBC\x81", {{"\xEF\xBC\x81"}}, strip);
    reject("a,b\r\nc", csv::errc::field_count_mismatch, 6);              // X-29
    reject("a\177b", csv::errc::control_character, 1);                   // X-30
    reject("a\0b"sv, csv::errc::control_character, 1);                   // X-31
    reject("h,h\r\n1,2\r\n", csv::errc::duplicate_header, 2, header());  // X-32
    accept("h,\r\n1,2\r\n", {{"h", ""}, {"1", "2"}}, header());          // X-33
    accept("h\r\n", {{"h"}}, header());                                  // X-34
    accept("\r\nh\r\n1\r\n", {{""}, {"h"}, {"1"}}, header());            // X-35
    // X-36 and X-37: every split of a byte order mark and of a sequence is
    // covered by the one-byte reading of read_all.
    accept("\357\273\277a,b", {{"a", "b"}}, strip);  // X-36
    accept("\xE2\x82\xAC", {{"\xE2\x82\xAC"}});      // X-37
}

void dialects() {
    // Delimiters and quotes.
    auto semicolon = csv::parse_options{};
    semicolon.dialect.delimiter = ';';
    accept("a;\"b;c\";d,e", {{"a", "b;c", "d,e"}}, semicolon);
    auto tab = csv::parse_options{};
    tab.dialect.delimiter = '\t';
    accept("a\t\"b\tc\"\r\n1\t2", {{"a", "b\tc"}, {"1", "2"}}, tab);
    auto single = csv::parse_options{};
    single.dialect.quote = '\'';
    accept("'a,''b',\"c", {{"a,'b", "\"c"}}, single);
    reject("a'b", csv::errc::quote_in_unquoted_field, 1, single);
    for (char const bad : {'"', 'a', '0', ' ', '\r', '\n', '\0', '\x80'}) {
        auto o = csv::parse_options{};
        o.dialect.delimiter = bad;
        reject("a", csv::errc::invalid_dialect, 0, o);
        BOOST_TEST(csv::validate(o.dialect) == csv::errc::invalid_dialect);
    }
    // The quote is never a character of number texts, so numbers are never escaped.
    for (char const bad : {',', 'x', '\t', ' ', '+', '-', '.', '0', 'e'}) {
        auto o = csv::parse_options{};
        o.dialect.quote = bad;
        BOOST_TEST(csv::validate(o.dialect) == csv::errc::invalid_dialect);
        if (bad != ',') {
            reject("a", csv::errc::invalid_dialect, 0, o);
        }
    }
    // Every other punctuation character can quote, even where it delimits elsewhere.
    std::size_t quotes = 0;
    for (int c = 0x21; c <= 0x7E; ++c) {
        auto const q = static_cast<char>(c);
        bool const alnum =
            (q >= '0' && q <= '9') || (q >= 'A' && q <= 'Z') || (q >= 'a' && q <= 'z');
        bool const number = q == '+' || q == '-' || q == '.';
        if (alnum || number || q == ',') {
            continue;
        }
        BOOST_TEST(csv::validate(csv::dialect{.quote = q}) == csv::errc::success);
        ++quotes;
    }
    BOOST_TEST_EQ(quotes, 28u);
    BOOST_TEST(csv::validate(csv::dialect{}) == csv::errc::success);

    // Line breaks.
    accept("a\r\nb\nc\n", {{"a"}, {"b"}, {"c"}}, lf());
    accept("\n\n", {{""}, {""}}, lf());
    reject("a\r", csv::errc::bare_cr, 1, lf());
    reject("\n", csv::errc::bare_lf, 0);
    reject("a,\"b\"\n", csv::errc::bare_lf, 5);

    // Final line break.
    auto required = csv::parse_options{};
    required.dialect.last = csv::final_break::required;
    reject("a", csv::errc::missing_final_terminator, 1, required);
    reject("a\r\nb", csv::errc::missing_final_terminator, 4, required);
    accept("a\r\nb\r\n", {{"a"}, {"b"}}, required);
    accept("", {}, required);

    // Blank lines.
    auto skip = csv::parse_options{};
    skip.dialect.blanks = csv::blank_lines::skip;
    accept("\r\n\r\na\r\n\r\nb\r\n\r\n", {{"a"}, {"b"}}, skip);
    accept("\r\n\r\n", {}, skip);
    reject("\r\r\n", csv::errc::bare_cr, 0, skip);
    reject("a\r\n\r", csv::errc::bare_cr, 3, skip);
    auto skip_lf = lf();
    skip_lf.dialect.blanks = csv::blank_lines::skip;
    accept("\n\na\n\r\nb", {{"a"}, {"b"}}, skip_lf);
    auto skip_header = skip;
    skip_header.dialect.header = csv::header_row::present;
    accept("\r\nh\r\n\r\n1\r\n", {{"h"}, {"1"}}, skip_header);
    reject("\r\n\r\n", csv::errc::missing_header, 4, skip_header);
    // A blank line is a record of one empty field, so a wider table refuses it.
    reject("a,b\r\n\r\nc,d\r\n", csv::errc::field_count_mismatch, 5);

    // Empty input.
    auto one = csv::parse_options{};
    one.dialect.empty = csv::empty_input::one_empty_field;
    accept("", {{""}}, one);
    accept("a", {{"a"}}, one);
    auto one_header = one;
    one_header.dialect.header = csv::header_row::present;
    accept("", {{""}}, one_header);
    auto strip_one = one;
    strip_one.dialect.bom = csv::bom_policy::strip;
    accept("\xEF\xBB\xBF", {{""}}, strip_one);

    // Terminal empty fields.
    auto terminal = csv::parse_options{};
    terminal.dialect.terminal = csv::terminal_empty::reject;
    reject("a,", csv::errc::trailing_delimiter, 1, terminal);
    reject(",", csv::errc::trailing_delimiter, 0, terminal);
    reject("a,b,\r\n", csv::errc::trailing_delimiter, 3, terminal);
    accept("a,\"\"", {{"a", ""}}, terminal);
    accept(",a", {{"", "a"}}, terminal);
    accept("\r\n", {{""}}, terminal);

    // Ragged rows.
    auto ragged = csv::parse_options{};
    ragged.dialect.ragged = csv::ragged_rows::allow;
    accept("a,b\r\nc\r\nd,e,f", {{"a", "b"}, {"c"}, {"d", "e", "f"}}, ragged);
    reject("a\r\nb,c", csv::errc::field_count_mismatch, 4);
    auto const more = failure_at("a\r\nb,c");
    BOOST_TEST_EQ(more.row, 1u);
    BOOST_TEST_EQ(more.field, 1u);

    // Byte order marks.
    auto strip = csv::parse_options{};
    strip.dialect.bom = csv::bom_policy::strip;
    accept("\xEF\xBB\xBF", {}, strip);
    accept("\xEF\xBB\xBF\r\n", {{""}}, strip);
    auto strip_header = strip;
    strip_header.dialect.header = csv::header_row::present;
    reject("\xEF\xBB\xBF", csv::errc::missing_header, 3, strip_header);
    reject("\xEF\xBB", csv::errc::invalid_utf8, 2, strip);
    reject("\xEF\xBB", csv::errc::invalid_utf8, 2);
    reject("\xEF", csv::errc::invalid_utf8, 1, strip);
    accept("\xEF\xBB\x80", {{"\xEF\xBB\x80"}}, strip);
    accept("a\xEF\xBB\xBF", {{"a\xEF\xBB\xBF"}});
    accept("\"\xEF\xBB\xBF\"", {{"\xEF\xBB\xBF"}});
    {
        error_code ec;
        csv::cursor const c("\357\273\277a"sv, ec, strip);
        BOOST_TEST(!ec);
        BOOST_TEST(c.current().bom);
        BOOST_TEST_EQ(c.current().offset, 3u);
        auto doc = csv::parse_view("\357\273\277a"sv, strip);
        BOOST_TEST(doc && doc->has_bom());
        BOOST_TEST_EQ(doc->rows()[0][0].offset(), 3u);
    }

    // Text validation.
    auto raw = csv::parse_options{};
    raw.dialect.text = csv::text_validation::none;
    accept("\xC3,\xFF\x00\x7F"sv, {{"\xC3", "\xFF\x00\x7F"s}}, raw);
    reject("\"a\tb\"", csv::errc::control_character, 2);
    accept("\"a\tb\"", {{"a\tb"}}, [] {
        csv::parse_options o;
        o.dialect.text = csv::text_validation::utf8_controls;
        return o;
    }());
}

void utf8() {
    accept("\xF0\x9F\x98\x80,\xE2\x82\xAC,\xC2\x80,\xF4\x8F\xBF\xBF",
           {{"\xF0\x9F\x98\x80", "\xE2\x82\xAC", "\xC2\x80", "\xF4\x8F\xBF\xBF"}});
    reject("\xC0\x80", csv::errc::invalid_utf8, 0);  // overlong two-byte lead
    reject("\xC1\xBF", csv::errc::invalid_utf8, 0);
    reject("\xE0\x80\x80", csv::errc::invalid_utf8, 1);      // overlong three-byte
    reject("\xED\xA0\x80", csv::errc::invalid_utf8, 1);      // surrogate
    reject("\xF0\x80\x80\x80", csv::errc::invalid_utf8, 1);  // overlong four-byte
    reject("\xF4\x90\x80\x80", csv::errc::invalid_utf8, 1);  // above U+10FFFF
    reject("\xF5\x80\x80\x80", csv::errc::invalid_utf8, 0);
    reject("\x80", csv::errc::invalid_utf8, 0);          // lone continuation
    reject("a\xE2\x82", csv::errc::invalid_utf8, 3);     // truncated at the end
    reject("\"\xE2\x82\"", csv::errc::invalid_utf8, 3);  // cut by a quote
    reject("\xE2\x82\r\n", csv::errc::invalid_utf8, 2);  // cut by a line break
    reject("\"\xE2\x82", csv::errc::unterminated_quote, 0);
}

void budgets() {
    auto const with = [](auto f) {
        csv::parse_options o;
        f(o.limits);
        return o;
    };
    // Field bytes count the raw field, quotes included.
    auto const field3 = with([](csv::limits& l) { l.max_field_bytes = 3; });
    accept("abc,de", {{"abc", "de"}}, field3);
    reject("abcd,e", csv::errc::field_limit_exceeded, 3, field3);
    accept("\"a\",bc", {{"a", "bc"}}, field3);
    reject("\"ab\"", csv::errc::field_limit_exceeded, 3, field3);
    reject(R"("""")", csv::errc::field_limit_exceeded, 3, field3);
    accept("abc\r\nxyz", {{"abc"}, {"xyz"}}, field3);
    reject("\342\202\254a", csv::errc::field_limit_exceeded, 3, field3);
    auto const field0 = with([](csv::limits& l) { l.max_field_bytes = 0; });
    accept(",\r\n,", {{"", ""}, {"", ""}}, field0);
    reject("a", csv::errc::field_limit_exceeded, 0, field0);
    reject("\"\"", csv::errc::field_limit_exceeded, 0, field0);
    // Record bytes include delimiters and the line break.
    auto const record5 = with([](csv::limits& l) { l.max_record_bytes = 5; });
    accept("a,b\r\nc,d\r\n", {{"a", "b"}, {"c", "d"}}, record5);
    reject("a,bc\r\n", csv::errc::record_limit_exceeded, 5, record5);
    accept("ab,cd", {{"ab", "cd"}}, record5);
    reject("ab,cde", csv::errc::record_limit_exceeded, 5, record5);
    reject("abc,d\r\n", csv::errc::record_limit_exceeded, 5, record5);
    reject("\"abcd\"", csv::errc::record_limit_exceeded, 5, record5);
    // Fields per record.
    auto const fields2 = with([](csv::limits& l) { l.max_fields = 2; });
    accept("a,b\r\nc,d", {{"a", "b"}, {"c", "d"}}, fields2);
    reject("a,b,c", csv::errc::too_many_fields, 3, fields2);
    auto const fields0 = with([](csv::limits& l) { l.max_fields = 0; });
    reject("a", csv::errc::too_many_fields, 0, fields0);
    accept("", {}, fields0);
    // Records.
    auto const records2 = with([](csv::limits& l) { l.max_records = 2; });
    accept("a\r\nb\r\n", {{"a"}, {"b"}}, records2);
    reject("a\r\nb\r\nc", csv::errc::too_many_records, 6, records2);
    // Input bytes, blank lines and the byte order mark included.
    auto const input4 = with([](csv::limits& l) { l.max_input_bytes = 4; });
    accept("a,bc", {{"a", "bc"}}, input4);
    accept("a\r\n", {{"a"}}, input4);
    reject("a,bcd", csv::errc::input_limit_exceeded, 4, input4);
    reject("a\r\nbc", csv::errc::input_limit_exceeded, 4, input4);
    reject("\"abcd\"", csv::errc::input_limit_exceeded, 4, input4);
    auto bom_input = with([](csv::limits& l) { l.max_input_bytes = 2; });
    bom_input.dialect.bom = csv::bom_policy::strip;
    reject("\xEF\xBB\xBF", csv::errc::input_limit_exceeded, 2, bom_input);
    // Header names, unescaped, all together.
    auto names = with([](csv::limits& l) { l.max_header_bytes = 4; });
    names.dialect.header = csv::header_row::present;
    accept("ab,cd\r\nlong,value", {{"ab", "cd"}, {"long", "value"}}, names);
    reject("ab,cde\r\n", csv::errc::header_limit_exceeded, 5, names);
    accept(R"("a""",b)", {{"a\"", "b"}}, names);
}

void positions() {
    auto const p = failure_at("a,b\r\nc,\"d\r\n");
    BOOST_TEST_EQ(p.offset, 7u);
    BOOST_TEST_EQ(p.row, 1u);
    BOOST_TEST_EQ(p.field, 1u);
    auto const q = failure_at("a,b\r\nc,d\r\ne,f\x01");
    BOOST_TEST_EQ(q.offset, 13u);
    BOOST_TEST_EQ(q.row, 2u);
    BOOST_TEST_EQ(q.field, 1u);
    auto const dup = failure_at("a,b,a\r\n", header());
    BOOST_TEST_EQ(dup.offset, 4u);
    BOOST_TEST_EQ(dup.field, 2u);
}

}  // namespace

int main() {
    fixture_f1();
    fixture_f2();
    rfc_examples();
    conformance_fixtures();
    dialects();
    utf8();
    budgets();
    positions();
    return boost::report_errors();
}
