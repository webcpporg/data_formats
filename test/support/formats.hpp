// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_TEST_SUPPORT_FORMATS_HPP
#define WEBCPP_DATA_FORMATS_TEST_SUPPORT_FORMATS_HPP

#include <webcpp/data_formats/bencode/codecs.hpp>
#include <webcpp/data_formats/bson/codecs.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
#include <webcpp/data_formats/csv/codecs.hpp>
#include <webcpp/data_formats/message_pack/codecs.hpp>
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <string_view>

namespace webcpp::test::formats {

enum class root_kind {
    value,
    document,
    table,
};

// Reference encodings for a record with a name and an unsigned 64-bit length.
// A table represents the record as one row. BSON uses a root document.
template <class Format, root_kind Root>
struct contract {
    using format_type = Format;
    static constexpr auto root = Root;
    std::string_view name;
    Format limited;
    std::string_view bytes;
    std::string_view invalid;
    // Two numeric rows, [[10, 20], [30, 40]], wrapped in a rows field for a document.
    std::string_view rows;
    std::string_view nested_exclusion{};
};

// This is the only list used by the shared C++ contract suites. Every entry
// reaches every visitor. The family checker compares it with the build graph.
template <class Visit>
void each(Visit&& visit) {
    using namespace std::string_view_literals;
    namespace df = webcpp::data_formats;
    visit(contract<df::bencode::format, root_kind::value>{
        .name = "bencode",
        .limited = {.limits = {.max_output_size = 4}},
        .bytes = "d6:lengthi42e4:name4:demoe"sv,
        .invalid = "d6:lengthi42e4:name4:dem"sv,
        .rows = "lli10ei20eeli30ei40eee"sv,
    });
    visit(contract<df::cbor::format, root_kind::value>{
        .name = "cbor",
        // Clang 23 mistakes the separator before .bytes for a trailing comma.
        // NOLINTNEXTLINE(readability-trailing-comma)
        .limited = {.encoding = {.max_output_bytes = 4}},
        .bytes = "\xa2\x64name\x64"
                 "demo\x66length\x18\x2a"sv,
        .invalid = "\xa2\x64name\x64"
                   "demo\x66length\x18"sv,
        .rows = "\x82\x82\x0a\x14\x82\x18\x1e\x18\x28"sv,
    });
    visit(contract<df::message_pack::formats::message_pack_t, root_kind::value>{
        .name = "message_pack",
        .limited = {.writing = {.max_output_bytes = 4}},
        .bytes = "\x82\xa4name\xa4"
                 "demo\xa6length\x2a"sv,
        .invalid = "\x82\xa4name\xa4"
                   "demo\xa6length\xcd\x01"sv,
        .rows = "\x92\x92\x0a\x14\x92\x1e\x28"sv,
    });
    visit(contract<df::bson::format, root_kind::document>{
        .name = "bson",
        .limited = {.limits = {.max_document_size = 10}},
        .bytes = "\x24\0\0\0\x02name\0\x05\0\0\0demo\0\x12length\0\x2a\0\0\0\0\0\0\0\0"sv,
        .invalid = "\x24\0\0\0\x02name\0\x05\0\0\0demo\0\x12length\0\x2a\0\0\0\0\0\0\0!"sv,
        .rows = "\x3c\0\0\0\x04rows\0\x31\0\0\0"
                "\x04\x30\0\x13\0\0\0\x10\x30\0\x0a\0\0\0\x10\x31\0\x14\0\0\0\0"
                "\x04\x31\0\x13\0\0\0\x10\x30\0\x1e\0\0\0\x10\x31\0\x28\0\0\0\0\0\0"sv,
    });
    visit(contract<df::ubjson::format, root_kind::value>{
        .name = "ubjson",
        .limited = {.output = {.max_output_size = 4}},
        .bytes = "{#U\x02U\x04nameSU\x04"
                 "demoU\x06lengthU\x2a"sv,
        .invalid = "{#U\x02U\x04nameSU\x04"
                   "demoU\x06lengthU"sv,
        .rows = "[[i\x0ai\x14][i\x1ei\x28]]"sv,
    });
    visit(contract<df::csv::format, root_kind::table>{
        .name = "csv",
        .limited = {.write = {.encoding = {.limits = {.max_input_bytes = 4}}}},
        .bytes = "name,length\r\ndemo,42\r\n"sv,
        .invalid = "name,length\r\ndemo,x\r\n"sv,
        .rows = "10,20\r\n30,40\r\n"sv,
        .nested_exclusion = "CSV rows have scalar columns. A nested record or map is not a cell.",
    });
}

}  // namespace webcpp::test::formats

#endif  // WEBCPP_DATA_FORMATS_TEST_SUPPORT_FORMATS_HPP
