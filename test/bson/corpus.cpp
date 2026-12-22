// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The MongoDB BSON corpus as an external oracle, read at run time with
// Boost.JSON. The corpus is committed unchanged in
// test/bson/external/bson-corpus with its licence, CC BY-NC-SA 3.0 US, by the
// owner's decision of 2026-12-19 (its README.md records the provenance). The
// test reads that directory, which test/bson/Jamfile names in
// WEBCPP_TEST_DATA_FORMATS_BSON_CORPUS and gives WASI programs; a first argument or the
// environment variable WEBCPP_DATA_FORMATS_BSON_CORPUS names another directory.
//
// Source: https://github.com/mongodb/specifications, directory
// source/bson-corpus/tests, commit 49d9ac24315a5d4b3d0ab367bdc42b4374dd5e6d.
// Adaptation: none; every one of its 31 JSON files is read.
//
// Checks: every canonical encoding is accepted by the parser, the cursor and
// the views with one trace and re-encoded bit for bit; every decode error is
// rejected identically by the three readers. Of the four degenerate
// encodings, three are arrays with keys other than "0", "1", ...: the strict
// default refuses them with invalid_array_key, the lenient array-key policy
// reads them, and the encoder writes them back canonically. The fourth is a
// regex whose options are unsorted: the default policy preserves options as
// read, the sorted policy refuses them with unsorted_regex_options, and the
// library has no canonicalising path (its encoder refuses unsorted options);
// the canonical form is produced by the test's re-encoder, which sorts and
// de-duplicates the options as a set before writing. Every Extended JSON
// spelling is checked, as are the Decimal128 and Extended JSON refusals.

#include "build.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>
#include <webcpp/data_formats/bson/decimal128_text.hpp>
#include <webcpp/data_formats/bson/extended_json.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/json/parse.hpp>
#include <boost/json/value.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#ifndef WEBCPP_TEST_DATA_FORMATS_BSON_CORPUS
#error \
    "test/Jamfile defines WEBCPP_TEST_DATA_FORMATS_BSON_CORPUS, the directory of the committed corpus"
#endif

namespace {

namespace bson = webcpp::data_formats::bson;
namespace json = boost::json;
using namespace webcpp::test;

constexpr auto files = std::to_array<std::string_view>({
    "array.json",        "binary.json",
    "boolean.json",      "code.json",
    "code_w_scope.json", "datetime.json",
    "dbpointer.json",    "dbref.json",
    "decimal128-1.json", "decimal128-2.json",
    "decimal128-3.json", "decimal128-4.json",
    "decimal128-5.json", "decimal128-6.json",
    "decimal128-7.json", "document.json",
    "double.json",       "int32.json",
    "int64.json",        "maxkey.json",
    "minkey.json",       "multi-type-deprecated.json",
    "multi-type.json",   "null.json",
    "oid.json",          "regex.json",
    "string.json",       "symbol.json",
    "timestamp.json",    "top.json",
    "undefined.json",
});

struct tally {
    std::size_t files{};
    std::size_t valid{};
    std::size_t valid_passed{};
    std::size_t degenerate{};
    std::size_t converted{};
    std::size_t decode_errors{};
    std::size_t decode_errors_passed{};
    std::size_t parse_errors{};
    std::size_t parse_errors_passed{};
    std::size_t canonical_text_passed{};
    std::size_t degenerate_text_passed{};
    std::size_t relaxed_text_passed{};
    std::size_t converted_text_passed{};
    std::size_t strict_refusals{};
    std::size_t unsorted_options{};
    std::map<std::string, std::size_t> codes;
};

std::string read_file(std::string const& path) {
    std::ifstream const in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string text_of(json::object const& o, std::string_view key) {
    auto const* v = o.if_contains(key);
    if (v == nullptr) {
        return {};
    }
    auto const* s = v->if_string();
    return (s != nullptr) ? std::string(*s) : std::string{};
}

bool same(outcome const& a, outcome const& b) {
    return a.ok == b.ok && a.code == b.code && a.offset == b.offset && a.trace == b.trace;
}

/** The three readers accept input with one trace. */
bool accepted(std::string const& where, bytes const& input, bson::parse_options const& o) {
    auto const p = via_parser(input, o);
    auto const c = via_cursor(input, o);
    auto const v = via_view(input, o);
    bool const ok = BOOST_TEST(p.ok && c.ok && v.ok) && BOOST_TEST(same(p, c) && same(c, v));
    if (!ok) {
        std::println("  {}: parser {}@{}, cursor {}@{}, view {}@{}", where, p.code.message(),
                     p.offset, c.code.message(), c.offset, v.code.message(), v.offset);
    }
    return ok;
}

/** A degenerate encoding: read leniently, written canonically, refused by a strict policy. */
bool degenerate_case(std::string const& where, bytes const& degenerate, bytes const& canonical,
                     tally& t) {
    ++t.degenerate;
    bson::parse_options lenient;
    lenient.array_keys = bson::array_key_policy::accept;
    bool ok = accepted(where + " degenerate", degenerate, lenient);
    error_code ec;
    auto const canonical_again = reencode(degenerate, ec, lenient);
    if (!BOOST_TEST(!ec) || !BOOST_TEST_EQ(to_hex(canonical_again), to_hex(canonical))) {
        std::println("  {}: degenerate round trip {}", where, ec.message());
        ok = false;
    }
    auto const strict = via_cursor(degenerate);
    if (!strict.ok) {
        ++t.strict_refusals;
        return BOOST_TEST(strict.code == bson::errc::invalid_array_key) && ok;
    }
    // Accepted by default: only the regex options differ from the canonical
    // form, and the sorted policy says so.
    ++t.unsorted_options;
    bson::parse_options sorted;
    sorted.regex_options = bson::regex_option_policy::sorted;
    auto const refused = via_cursor(degenerate, sorted);
    return BOOST_TEST(!refused.ok) &&
           BOOST_TEST(refused.code == bson::errc::unsorted_regex_options) && ok;
}

boost::system::result<bytes> from_extended_json(std::string_view text) {
    bytes output;
    bson::append_sink<bytes> sink(output);
    bson::encoder<bson::append_sink<bytes>> out(sink);
    if (auto const r = bson::adapters::write(out, bson::extended_json{text}); !r) {
        return r.error();
    }
    return output;
}

bool check_decimal(bytes const& raw, std::string_view key, std::string_view expected) {
    auto const doc = bson::parse_view(raw);
    if (!BOOST_TEST(doc.has_value())) {
        return false;
    }
    auto const item = doc->root().at(key);
    if (!BOOST_TEST(item.has_value())) {
        return false;
    }
    auto const value = item->as_decimal128();
    return BOOST_TEST(value.has_value()) &&
           BOOST_TEST_EQ(bson::format_decimal128(*value), expected);
}

// Check the canonical representation of the original bits even for NaNs
// and noncanonical zeroes whose encoding is lost through text.
bool check_decimal_text(bytes const& canonical, bytes const& written, std::string_view key,
                        std::string_view text) {
    error_code ec;
    auto const root = json::parse(text, ec);
    if (!BOOST_TEST(!ec && root.is_object())) {
        return false;
    }
    auto const* item = root.get_object().if_contains(key);
    if (!BOOST_TEST(item != nullptr && item->is_object())) {
        return false;
    }
    auto const decimal = text_of(item->get_object(), "$numberDecimal");
    return check_decimal(canonical, key, decimal) && check_decimal(written, key, decimal);
}

bool check_lossy_double(bytes const& written, std::string_view key) {
    auto const doc = bson::parse_view(written);
    if (!BOOST_TEST(doc.has_value())) {
        return false;
    }
    auto const item = doc->root().at(key);
    if (!BOOST_TEST(item.has_value())) {
        return false;
    }
    auto const value = item->as_double();
    return BOOST_TEST(value && std::isnan(*value));
}

bool check_text(json::object const& c, std::string_view field, bytes const& expected,
                std::string_view type, std::string_view key) {
    auto const written = from_extended_json(text_of(c, field));
    if (!BOOST_TEST(written.has_value())) {
        std::println("  {}: {}: {}", field, text_of(c, "description"), written.error().message());
        return false;
    }
    auto const* lossy = c.if_contains("lossy");
    if (type == "0x13" &&
        !check_decimal_text(expected, *written, key, text_of(c, "canonical_extjson"))) {
        return false;
    }
    if (lossy != nullptr && lossy->is_bool() && lossy->get_bool()) {
        return type == "0x13" || (type == "0x01" && check_lossy_double(*written, key));
    }
    // Relaxed JSON loses the integer width. A small int64 becomes int32.
    if (field == "relaxed_extjson" && type == "0x12") {
        auto const original = bson::parse_view(expected);
        if (!BOOST_TEST(original.has_value())) {
            return false;
        }
        auto const item = original->root().at(key);
        if (!BOOST_TEST(item.has_value())) {
            return false;
        }
        auto const n = item->as_int64();
        if (!BOOST_TEST(n.has_value())) {
            return false;
        }
        if (std::in_range<std::int32_t>(*n)) {
            return BOOST_TEST(*written == doc({elem(0x10, key, i32(*n))}));
        }
    }
    return BOOST_TEST_EQ(to_hex(*written), to_hex(expected));
}

void text_cases(json::object const& c, bytes const& canonical, std::string_view type,
                std::string_view key, tally& t) {
    if (check_text(c, "canonical_extjson", canonical, type, key)) {
        ++t.canonical_text_passed;
    }
    if (c.contains("degenerate_extjson") &&
        check_text(c, "degenerate_extjson", canonical, type, key)) {
        ++t.degenerate_text_passed;
    }
    if (c.contains("relaxed_extjson") && check_text(c, "relaxed_extjson", canonical, type, key)) {
        ++t.relaxed_text_passed;
    }
    if (c.contains("converted_extjson") &&
        check_text(c, "converted_extjson", hex(text_of(c, "converted_bson")), type, key)) {
        ++t.converted_text_passed;
    }
}

bool parse_error(std::string_view type, std::string_view text) {
    if (type == "0x13") {
        auto const parsed = bson::parse_decimal128(text);
        return BOOST_TEST(!parsed && parsed.error() == bson::errc::invalid_decimal128_text);
    }
    // These strings are well-formed JSON. The wrapper or the BSON encoder
    // must reject them for reasons beyond JSON syntax.
    error_code ec;
    auto const root = json::parse(text, ec);
    if (!BOOST_TEST(!ec && root.is_object())) {
        return false;
    }
    auto const written = from_extended_json(text);
    return BOOST_TEST(!written && (written.error() == bson::errc::invalid_extended_json ||
                                   written.error() == bson::errc::embedded_null));
}

void valid_case(std::string const& where, json::object const& c, tally& t, std::string_view type,
                std::string_view key) {
    ++t.valid;
    auto const canonical = hex(text_of(c, "canonical_bson"));
    text_cases(c, canonical, type, key, t);
    bool ok = accepted(where, canonical, {});
    error_code ec;
    auto const again = reencode(canonical, ec);
    if (!BOOST_TEST(!ec) || !BOOST_TEST_EQ(to_hex(again), to_hex(canonical))) {
        std::println("  {}: round trip {}", where, ec.message());
        ok = false;
    }
    if (auto const d = text_of(c, "degenerate_bson"); !d.empty()) {
        ok = degenerate_case(where, hex(d), canonical, t) && ok;
    }
    if (auto const v = text_of(c, "converted_bson"); !v.empty()) {
        ++t.converted;
        ok = accepted(where + " converted", hex(v), {}) && ok;
    }
    if (ok) {
        ++t.valid_passed;
    }
}

void error_case(std::string const& where, json::object const& c, tally& t) {
    ++t.decode_errors;
    auto const input = hex(text_of(c, "bson"));
    auto const p = via_parser(input);
    auto const k = via_cursor(input);
    auto const v = via_view(input);
    bool const ok = BOOST_TEST(!p.ok && !k.ok && !v.ok) &&
                    BOOST_TEST(p.code == k.code && k.code == v.code) &&
                    BOOST_TEST(p.offset == k.offset && k.offset == v.offset);
    if (!ok) {
        std::println("  {}: parser {}@{}, cursor {}@{}, view {}@{}", where, p.code.message(),
                     p.offset, k.code.message(), k.offset, v.code.message(), v.offset);
        return;
    }
    ++t.decode_errors_passed;
    ++t.codes[k.code.message()];
}

void run_file(std::string const& directory, std::string_view name, tally& t) {
    auto const path = directory + "/" + std::string(name);
    auto const text = read_file(path);
    error_code ec;
    auto const doc = json::parse(text, ec);
    if (!BOOST_TEST(!ec) || !BOOST_TEST(doc.is_object())) {
        std::println("cannot read {}", path);
        return;
    }
    ++t.files;
    auto const& top = doc.get_object();
    auto const each = [&](std::string_view key, auto&& f) {
        auto const* list = top.if_contains(key);
        if (list == nullptr || !list->is_array()) {
            return;
        }
        for (auto const& item : list->get_array()) {
            if (!BOOST_TEST(item.is_object())) {
                continue;
            }
            auto const& c = item.get_object();
            f(std::string(name) + ": " + text_of(c, "description"), c);
        }
    };
    auto const type = text_of(top, "bson_type");
    auto const field = text_of(top, "test_key");
    each("valid",
         [&](std::string const& w, json::object const& c) { valid_case(w, c, t, type, field); });
    each("decodeErrors", [&](std::string const& w, json::object const& c) { error_case(w, c, t); });
    each("parseErrors", [&](std::string const& w, json::object const& c) {
        ++t.parse_errors;
        if (parse_error(type, text_of(c, "string"))) {
            ++t.parse_errors_passed;
        } else {
            std::println("  unexpected parse result for {}", w);
        }
    });
}

/** The value of an environment variable, empty when it is unset. */
std::string environment(char const* name) {
#ifdef _MSC_VER
    // The MSVC runtime deprecates std::getenv (C4996, an error under /WX) for
    // _dupenv_s, which returns a copy that the caller frees.
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string copied(value);
    std::free(value);
    return copied;
#else
    char const* const value = std::getenv(name);
    return (value != nullptr) ? std::string(value) : std::string();
#endif
}

/** The directory to read: the first argument, else WEBCPP_DATA_FORMATS_BSON_CORPUS, else the
 * committed one. */
std::string directory_of(int argc, char* const* argv) {
    if (argc > 1 && argv[1][0] != 0) {
        return argv[1];
    }
    if (auto named = environment("WEBCPP_DATA_FORMATS_BSON_CORPUS"); !named.empty()) {
        return named;
    }
    return WEBCPP_TEST_DATA_FORMATS_BSON_CORPUS;
}

}  // namespace

int main(int argc, char* const* argv) {
    auto const directory = directory_of(argc, argv);
    bool const committed = directory == WEBCPP_TEST_DATA_FORMATS_BSON_CORPUS;
    tally t;
    for (auto const name : files) {
        run_file(directory, name, t);
    }
    // The inventory of the corpus at 49d9ac2 (test/bson/external/bson-corpus/README.md).
    BOOST_TEST_EQ(t.files, files.size());
    BOOST_TEST_EQ(t.valid, 731U);
    BOOST_TEST_EQ(t.valid_passed, t.valid);
    BOOST_TEST_EQ(t.decode_errors, 75U);
    BOOST_TEST_EQ(t.decode_errors_passed, t.decode_errors);
    BOOST_TEST_EQ(t.parse_errors, 180U);
    BOOST_TEST_EQ(t.parse_errors_passed, t.parse_errors);
    BOOST_TEST_EQ(t.canonical_text_passed, t.valid);
    BOOST_TEST_EQ(t.degenerate_text_passed, 325U);
    BOOST_TEST_EQ(t.relaxed_text_passed, 27U);
    BOOST_TEST_EQ(t.converted_text_passed, t.converted);
    BOOST_TEST_EQ(t.degenerate, 4U);
    BOOST_TEST_EQ(t.converted, 11U);
    BOOST_TEST_EQ(t.strict_refusals, 3U);
    BOOST_TEST_EQ(t.unsorted_options, 1U);
    std::println("corpus: {} files of the {} directory", t.files,
                 committed ? "committed" : "named");
    std::println(
        "corpus: {} of {} valid cases passed: {} degenerate ({} array keys, {} unsorted "
        "regex options), {} converted",
        t.valid_passed, t.valid, t.degenerate, t.strict_refusals, t.unsorted_options, t.converted);
    std::println("corpus: {} of {} decode errors passed", t.decode_errors_passed, t.decode_errors);
    std::println("corpus: {} of {} parse errors passed", t.parse_errors_passed, t.parse_errors);
    std::println("corpus: Extended JSON: {} canonical, {} degenerate, {} relaxed, {} converted",
                 t.canonical_text_passed, t.degenerate_text_passed, t.relaxed_text_passed,
                 t.converted_text_passed);
    for (auto const& [code, n] : t.codes) {
        std::println("  {:32} {}", code, n);
    }
    return boost::report_errors();
}
