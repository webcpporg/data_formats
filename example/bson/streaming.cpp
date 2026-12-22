// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <span>
#include <webcpp/data_formats/bson/codecs.hpp>

#include <webcpp/data_formats/bson.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using code = boost::system::error_code;

namespace {

// Print each callback; fragments of keys and strings arrive as they come.
// The printer keeps no state, so its callbacks are static members.
struct printer {
    static bool say(char const* what) {
        std::println("  {}", what);
        return true;
    }

    static bool say(char const* what, std::string_view s) {
        std::println("  {} \"{}\"", what, s);
        return true;
    }

    static bool on_document_begin(std::size_t n, code& /*unused*/) {
        std::println("  document of {} bytes", n);
        return true;
    }

    static bool on_document_end(std::size_t n, code& /*unused*/) {
        std::println("  end of document, {} elements", n);
        return true;
    }

    static bool on_array_begin(std::size_t /*unused*/, code& /*unused*/) { return say("array"); }

    static bool on_array_end(std::size_t /*unused*/, code& /*unused*/) {
        return say("end of array");
    }

    static bool on_key_part(std::string_view s, code& /*unused*/) { return say("key part", s); }

    static bool on_key(std::string_view s, code& /*unused*/) { return say("key", s); }

    static bool on_string_part(std::string_view s, code& /*unused*/) {
        return say("string part", s);
    }

    static bool on_string(std::string_view s, code& /*unused*/) { return say("string", s); }

    static bool on_int32(std::int32_t v, code& /*unused*/) {
        std::println("  int32 {}", v);
        return true;
    }

    static bool on_int64(std::int64_t v, code& /*unused*/) {
        std::println("  int64 {}", v);
        return true;
    }

    static bool on_text_size(bson::element_type /*unused*/, std::size_t n, code& /*unused*/) {
        std::println("  text of {} bytes follows", n);
        return true;
    }

    // Other BSON types are not expected here: refuse them.
    static bool on_double(double /*unused*/, code& /*unused*/) { return false; }

    static bool on_bool(bool /*unused*/, code& /*unused*/) { return false; }

    static bool on_null(code& /*unused*/) { return false; }

    static bool on_undefined(code& /*unused*/) { return false; }

    static bool on_min_key(code& /*unused*/) { return false; }

    static bool on_max_key(code& /*unused*/) { return false; }

    static bool on_datetime(std::int64_t /*unused*/, code& /*unused*/) { return false; }

    static bool on_timestamp(bson::timestamp /*unused*/, code& /*unused*/) { return false; }

    static bool on_object_id(bson::object_id const& /*unused*/, code& /*unused*/) { return false; }

    static bool on_decimal128(bson::decimal128 const& /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_javascript_part(std::string_view /*unused*/, code& /*unused*/) { return false; }

    static bool on_javascript(std::string_view /*unused*/, code& /*unused*/) { return false; }

    static bool on_symbol_part(std::string_view /*unused*/, code& /*unused*/) { return false; }

    static bool on_symbol(std::string_view /*unused*/, code& /*unused*/) { return false; }

    static bool on_binary_part(bson::byte_view /*unused*/, std::uint8_t /*unused*/,
                               code& /*unused*/) {
        return false;
    }

    static bool on_binary(bson::byte_view /*unused*/, std::uint8_t /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_regex_pattern_part(std::string_view /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_regex_pattern(std::string_view /*unused*/, code& /*unused*/) { return false; }

    static bool on_regex_options_part(std::string_view /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_regex_options(std::string_view /*unused*/, code& /*unused*/) { return false; }

    static bool on_db_pointer_namespace_part(std::string_view /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_db_pointer_namespace(std::string_view /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_db_pointer_id(bson::object_id const& /*unused*/, code& /*unused*/) {
        return false;
    }

    static bool on_code_with_scope_begin(std::size_t /*unused*/, code& /*unused*/) { return false; }

    static bool on_code_with_scope_end(code& /*unused*/) { return false; }
};

struct message {
    std::string name;
    std::int64_t n{};
    std::vector<std::int32_t> list;
};
BOOST_DESCRIBE_STRUCT(message, (), (name, n, list))

// Print the keys of every document a generic cursor delivers.
struct key_printer {
    wire::flow operator()(wire::event const& e, code& /*unused*/) {
        if (e.where == wire::position::key) {
            std::println("  key \"{}\" at depth {}", bson::as_text(e.data), e.depth);
        }
        return wire::flow::next;
    }
};

}  // namespace

int main() {
    code ec;
    auto const bytes_result = webcpp::codecs::encode(
        bson::format(), message{.name = "streamed text", .n = 7, .list = {1, 2}});
    if (!bytes_result) {
        return 1;
    }
    auto const& bytes = std::as_bytes(std::span(*bytes_result));
    if (ec) {
        return 1;
    }

    // Feed the document in fragments of 9 bytes, as a socket would deliver it.
    std::println("push parser, {} bytes in fragments of 9:", bytes.size());
    bson::basic_parser<printer> parser({});
    bson::byte_view rest(bytes);
    while (!parser.done()) {
        auto const piece = rest.first(rest.size() < 9 ? rest.size() : 9);
        auto const used = parser.write_some(piece.size() != rest.size(), piece, ec);
        if (ec) {
            return 2;
        }
        rest = rest.subspan(used);
    }

    // The same message parsed directly into a record, one byte at a time.
    message typed;
    bson::parser_for<message> into(bson::parse_options(), &typed);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        into.write_some(i + 1 != bytes.size(), bson::byte_view(bytes).subspan(i, 1), ec);
    }
    std::println("typed, one byte at a time: {}, name \"{}\", n {}, {} list items",
                 ec ? ec.message() : "ok", typed.name, typed.n, typed.list.size());

    // Two documents back to back, read with a cursor in sequence framing.
    std::vector<std::byte> two(bytes.begin(), bytes.end());
    two.insert(two.end(), bytes.begin(), bytes.end());
    bson::wire_cursor cursor(two, ec, bson::parse_options(), bson::framing::sequence);
    key_printer keys;
    std::println("generic cursor over two documents:");
    wire::drive(cursor, keys, ec);
    std::println("drive: {}", ec ? ec.message() : "completed");

    // A truncated buffer is an error, never a normal end.
    bson::cursor const cut(bson::byte_view(bytes).first(bytes.size() - 1), ec);
    std::println("truncated: {} at offset {}", ec.message(), cut.error_offset());
}

// end::program[]
