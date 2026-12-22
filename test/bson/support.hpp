// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Shared test helpers: hexadecimal fixtures, one logical trace per reader
// (parser, cursor, views) and a re-encoder from native events to the encoder.

#ifndef WEBCPP_DATA_FORMATS_BSON_TEST_SUPPORT_HPP
#define WEBCPP_DATA_FORMATS_BSON_TEST_SUPPORT_HPP

#include <webcpp/data_formats/bson.hpp>

#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace webcpp::test {

namespace bson = webcpp::data_formats::bson;
using boost::system::error_code;

/** End the program with the errors counted so far when a check fails. */
inline void require(bool ok) {
    if (!ok) {
        std::exit(boost::report_errors());
    }
}

/** Decode hexadecimal text, ignoring spaces, in either case. */
inline std::vector<std::byte> hex(std::string_view text) {
    std::vector<std::byte> out;
    auto const nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    int high = -1;
    for (char const c : text) {
        auto const v = nibble(c);
        if (v < 0) {
            continue;
        }
        if (high < 0) {
            high = v;
        } else {
            out.push_back(static_cast<std::byte>((high * 16) + v));
            high = -1;
        }
    }
    return out;
}

/** Lowercase hexadecimal of bytes. */
inline std::string to_hex(bson::byte_view bytes) {
    static constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    for (auto const b : bytes) {
        auto const v = static_cast<unsigned>(b);
        out += digits[v >> 4U];
        out += digits[v & 15U];
    }
    return out;
}

/** Quote text with every byte outside printable ASCII escaped. */
inline std::string quote(std::string_view s) {
    static constexpr std::string_view digits = "0123456789abcdef";
    std::string out = "\"";
    for (char const c : s) {
        auto const v = static_cast<unsigned char>(c);
        if (v < 0x20 || v >= 0x7f || c == '"' || c == '\\') {
            out += "\\x";
            out += digits[v >> 4U];
            out += digits[v & 15U];
        } else {
            out += c;
        }
    }
    return out + "\"";
}

/** Append one token and a separator. */
inline void token(std::string& trace, std::string const& t) {
    trace += t;
    trace += ' ';
}

/** The trace token of a scalar. */
inline std::string scalar_token(bson::element_type t, std::uint64_t value, bson::byte_view data) {
    using bson::element_type;
    switch (t) {
        case element_type::float64: return "d" + to_hex(data);
        case element_type::int32: return "i" + std::to_string(static_cast<std::int32_t>(value));
        case element_type::int64: return "l" + std::to_string(static_cast<std::int64_t>(value));
        case element_type::datetime: return "t" + std::to_string(static_cast<std::int64_t>(value));
        case element_type::timestamp:
            return "T" + std::to_string(value & 0xffffffffu) + "," + std::to_string(value >> 32U);
        case element_type::boolean: return (value != 0u) ? "true" : "false";
        case element_type::null: return "null";
        case element_type::undefined: return "undefined";
        case element_type::min_key: return "minkey";
        case element_type::max_key: return "maxkey";
        case element_type::object_id: return "o" + to_hex(data);
        case element_type::decimal128: return "D" + to_hex(data);
        default: return "?";
    }
}

/** The trace tag of a text event: string, symbol, JavaScript code, or code with scope. */
inline char const* text_tag(bson::element_type t) {
    switch (t) {
        case bson::element_type::string: return "s";
        case bson::element_type::symbol: return "y";
        case bson::element_type::javascript: return "j";
        default: return "c";
    }
}

/** The outcome of reading one input with one reader. */
struct outcome {
    /** The reader accepted the whole input. */
    bool ok{};
    /** The failure, if any. */
    error_code code;
    /** Its offset. */
    std::size_t offset{};
    /** The logical trace of the delivered events. */
    std::string trace;
};

/** Build a logical trace from native events, joining fragments. */
struct event_tracer {
    std::string trace;
    std::string text;
    std::string pattern;
    std::string collection;

    void operator()(bson::event const& e) {
        using bson::element_type;
        using bson::event_kind;
        text.append(e.text());
        if (e.partial) {
            return;
        }
        switch (e.kind) {
            case event_kind::document_begin: token(trace, "{"); break;
            case event_kind::document_end: token(trace, "}"); break;
            case event_kind::array_begin: token(trace, "["); break;
            case event_kind::array_end: token(trace, "]"); break;
            case event_kind::key: token(trace, "k" + quote(text)); break;
            case event_kind::scalar: token(trace, scalar_token(e.type, e.value, e.data)); break;
            case event_kind::text: {
                token(trace, text_tag(e.type) + quote(text));
                break;
            }
            case event_kind::binary:
                token(trace, "x" + std::to_string(e.subtype) + ":" + to_hex(bson::as_bytes(text)));
                break;
            case event_kind::regex_pattern: pattern = text; break;
            case event_kind::regex_options: token(trace, "r" + quote(pattern) + quote(text)); break;
            case event_kind::db_pointer_namespace: collection = text; break;
            case event_kind::db_pointer_id:
                token(trace, "p" + quote(collection) + to_hex(e.data));
                break;
            case event_kind::code_with_scope_begin: token(trace, "("); break;
            case event_kind::code_with_scope_end: token(trace, ")"); break;
        }
        text.clear();
    }
};

/** A basic_parser handler recording the same logical trace from named callbacks. */
struct trace_handler {
    std::string trace;
    std::string text;
    std::string pattern;
    std::string collection;
    std::size_t text_sizes{};
    std::size_t binary_sizes{};
    /** Fail with this code at the nth callback (counted from 1), when nonzero. */
    std::size_t fail_at{};
    std::size_t calls{};
    bool fail_silently{};

    bool step(error_code& ec) {
        if ((fail_at != 0u) && ++calls == fail_at) {
            if (!fail_silently) {
                ec = bson::make_error_code(bson::errc::unsupported_value);
            }
            return false;
        }
        return true;
    }

    bool emit(std::string const& t, error_code& ec) {
        if (!step(ec)) {
            return false;
        }
        token(trace, t);
        text.clear();
        return true;
    }

    bool part(std::string_view s, error_code& ec) {
        text.append(s);
        return step(ec);
    }

    bool on_document_begin(std::size_t /*unused*/, error_code& ec) { return emit("{", ec); }

    bool on_document_end(std::size_t /*unused*/, error_code& ec) { return emit("}", ec); }

    bool on_array_begin(std::size_t /*unused*/, error_code& ec) { return emit("[", ec); }

    bool on_array_end(std::size_t /*unused*/, error_code& ec) { return emit("]", ec); }

    bool on_key_part(std::string_view s, error_code& ec) { return part(s, ec); }

    bool on_key(std::string_view s, error_code& ec) {
        text.append(s);
        return emit("k" + quote(text), ec);
    }

    bool scalar(bson::element_type t, std::uint64_t v, bson::byte_view d, error_code& ec) {
        return emit(scalar_token(t, v, d), ec);
    }

    bool on_double(double v, error_code& ec) {
        auto const bits = std::bit_cast<std::uint64_t>(v);
        std::array<std::byte, 8> b{};
        for (std::size_t i = 0; i < b.size(); ++i) {
            b[i] = static_cast<std::byte>(bits >> (8 * i));
        }
        return scalar(bson::element_type::float64, bits, b, ec);
    }

    bool on_int32(std::int32_t v, error_code& ec) {
        return scalar(bson::element_type::int32,
                      static_cast<std::uint64_t>(static_cast<std::int64_t>(v)), {}, ec);
    }

    bool on_int64(std::int64_t v, error_code& ec) {
        return scalar(bson::element_type::int64, static_cast<std::uint64_t>(v), {}, ec);
    }

    bool on_datetime(std::int64_t v, error_code& ec) {
        return scalar(bson::element_type::datetime, static_cast<std::uint64_t>(v), {}, ec);
    }

    bool on_timestamp(bson::timestamp t, error_code& ec) {
        return scalar(bson::element_type::timestamp,
                      (static_cast<std::uint64_t>(t.seconds) << 32U) | t.increment, {}, ec);
    }

    bool on_bool(bool v, error_code& ec) {
        return scalar(bson::element_type::boolean, static_cast<std::uint64_t>(v), {}, ec);
    }

    bool on_null(error_code& ec) { return scalar(bson::element_type::null, 0, {}, ec); }

    bool on_undefined(error_code& ec) { return scalar(bson::element_type::undefined, 0, {}, ec); }

    bool on_min_key(error_code& ec) { return scalar(bson::element_type::min_key, 0, {}, ec); }

    bool on_max_key(error_code& ec) { return scalar(bson::element_type::max_key, 0, {}, ec); }

    bool on_object_id(bson::object_id const& id, error_code& ec) {
        return scalar(bson::element_type::object_id, 0, id.bytes, ec);
    }

    bool on_decimal128(bson::decimal128 const& d, error_code& ec) {
        return scalar(bson::element_type::decimal128, 0, d.bytes, ec);
    }

    bool on_string_part(std::string_view s, error_code& ec) { return part(s, ec); }

    bool on_string(std::string_view s, error_code& ec) {
        text.append(s);
        return emit("s" + quote(text), ec);
    }

    bool on_symbol_part(std::string_view s, error_code& ec) { return part(s, ec); }

    bool on_symbol(std::string_view s, error_code& ec) {
        text.append(s);
        return emit("y" + quote(text), ec);
    }

    bool in_scope_code{};

    bool on_javascript_part(std::string_view s, error_code& ec) { return part(s, ec); }

    bool on_javascript(std::string_view s, error_code& ec) {
        text.append(s);
        const auto* const tag = in_scope_code ? "c" : "j";
        in_scope_code = false;
        return emit(tag + quote(text), ec);
    }

    bool on_binary_part(bson::byte_view b, std::uint8_t /*unused*/, error_code& ec) {
        return part(bson::as_text(b), ec);
    }

    bool on_binary(bson::byte_view b, std::uint8_t subtype, error_code& ec) {
        text.append(bson::as_text(b));
        return emit("x" + std::to_string(subtype) + ":" + to_hex(bson::as_bytes(text)), ec);
    }

    bool on_regex_pattern_part(std::string_view s, error_code& ec) { return part(s, ec); }

    bool on_regex_pattern(std::string_view s, error_code& ec) {
        text.append(s);
        pattern = text;
        text.clear();
        return step(ec);
    }

    bool on_regex_options_part(std::string_view s, error_code& ec) { return part(s, ec); }

    bool on_regex_options(std::string_view s, error_code& ec) {
        text.append(s);
        return emit("r" + quote(pattern) + quote(text), ec);
    }

    bool on_db_pointer_namespace_part(std::string_view s, error_code& ec) { return part(s, ec); }

    bool on_db_pointer_namespace(std::string_view s, error_code& ec) {
        text.append(s);
        collection = text;
        text.clear();
        return step(ec);
    }

    bool on_db_pointer_id(bson::object_id const& id, error_code& ec) {
        return emit("p" + quote(collection) + to_hex(id.bytes), ec);
    }

    bool on_code_with_scope_begin(std::size_t /*unused*/, error_code& ec) {
        in_scope_code = true;
        return emit("(", ec);
    }

    bool on_code_with_scope_end(error_code& ec) { return emit(")", ec); }

    bool on_text_size(bson::element_type /*unused*/, std::size_t /*unused*/,
                      error_code& /*unused*/) {
        ++text_sizes;
        return true;
    }

    bool on_binary_size(std::size_t /*unused*/, std::uint8_t /*unused*/, error_code& /*unused*/) {
        ++binary_sizes;
        return true;
    }
};

/** Read with the push parser in one final write. */
inline outcome via_parser(bson::byte_view input, bson::parse_options const& options = {}) {
    bson::basic_parser<trace_handler> p(options);
    error_code ec;
    auto const n = p.write_some(false, input, ec);
    outcome r;
    r.trace = p.handler().trace;
    if (ec) {
        r.code = ec;
        r.offset = p.error_offset();
        return r;
    }
    if (n != input.size()) {
        r.code = bson::errc::trailing_data;
        r.offset = n;
        return r;
    }
    r.ok = p.done();
    return r;
}

/** Read with the cursor (single framing). */
inline outcome via_cursor(bson::byte_view input,
                          bson::parse_options const& options = bson::parse_options(),
                          bson::framing mode = bson::framing::single) {
    error_code ec;
    bson::cursor c(input, ec, options, mode);
    event_tracer t;
    while (!c.done()) {
        t(c.current());
        c.next(ec);
    }
    outcome r;
    r.trace = t.trace;
    r.code = c.error();
    r.offset = c.error_offset();
    r.ok = !r.code;
    return r;
}

/** The trace token of a scalar view value. */
inline std::string scalar_token(bson::views::value_view v) {
    using bson::element_type;
    std::uint64_t value = 0;
    switch (v.kind()) {
        case element_type::int32:
            value = static_cast<std::uint64_t>(static_cast<std::int64_t>(*v.as_int32()));
            break;
        case element_type::int64: value = static_cast<std::uint64_t>(*v.as_int64()); break;
        case element_type::datetime: value = static_cast<std::uint64_t>(*v.as_datetime()); break;
        case element_type::timestamp: {
            auto const ts = *v.as_timestamp();
            value = (static_cast<std::uint64_t>(ts.seconds) << 32U) | ts.increment;
            break;
        }
        case element_type::boolean: value = static_cast<std::uint64_t>(*v.as_bool()); break;
        default: break;
    }
    return scalar_token(v.kind(), value, v.encoded_bytes());
}

/** Append the logical trace of a view value, with an explicit stack (no recursion). */
inline void walk(bson::views::value_view root, std::string& trace) {
    using bson::element_type;

    struct item {
        std::optional<bson::views::value_view> value;
        std::string text;
    };

    std::vector<item> work;
    work.push_back({.value = root, .text = {}});
    // Push members so that the first key is taken first.
    auto const members = [&](bson::views::object_view m) {
        std::vector<std::pair<std::string_view, bson::views::value_view>> all(m.begin(), m.end());
        for (auto& it : std::views::reverse(all)) {
            work.push_back({.value = it.second, .text = {}});
            work.push_back({.value = std::nullopt, .text = "k" + quote(it.first)});
        }
    };
    while (!work.empty()) {
        auto next = std::move(work.back());
        work.pop_back();
        if (!next.value) {
            token(trace, next.text);
            continue;
        }
        auto const v = *next.value;
        switch (v.kind()) {
            case element_type::document:
                token(trace, "{");
                work.push_back({.value = std::nullopt, .text = "}"});
                members(*v.as_document());
                break;
            case element_type::array: {
                token(trace, "[");
                work.push_back({.value = std::nullopt, .text = "]"});
                std::vector<bson::views::value_view> all(v.as_array()->begin(),
                                                         v.as_array()->end());
                for (auto& it : std::views::reverse(all)) {
                    work.push_back({.value = it, .text = {}});
                }
                break;
            }
            case element_type::string: token(trace, "s" + quote(*v.as_string())); break;
            case element_type::javascript: token(trace, "j" + quote(*v.as_javascript())); break;
            case element_type::symbol: token(trace, "y" + quote(*v.as_symbol())); break;
            case element_type::binary: {
                auto const b = *v.as_binary();
                token(trace, "x" + std::to_string(b.subtype) + ":" + to_hex(b.data));
                break;
            }
            case element_type::regex: {
                auto const r = *v.as_regex();
                token(trace, "r" + quote(r.pattern) + quote(r.options));
                break;
            }
            case element_type::db_pointer: {
                auto p = *v.as_db_pointer();
                token(trace, "p" + quote(p.collection) + to_hex(p.id.bytes));
                break;
            }
            case element_type::javascript_with_scope: {
                auto const c = *v.as_code_with_scope();
                token(trace, "(");
                token(trace, "c" + quote(c.code));
                token(trace, "{");
                work.push_back({.value = std::nullopt, .text = ")"});
                work.push_back({.value = std::nullopt, .text = "}"});
                members(c.scope);
                break;
            }
            default: token(trace, scalar_token(v)); break;
        }
    }
}

/** Index with a view and walk it. */
inline outcome via_view(bson::byte_view input, bson::parse_options const& options = {}) {
    outcome r;
    auto doc = bson::parse_view(input, options);
    if (!doc) {
        r.code = doc.error().code;
        r.offset = doc.error().offset;
        return r;
    }
    walk(doc->root(), r.trace);
    r.ok = true;
    return r;
}

/** Feed native events from a cursor into an encoder: the native round trip. */
template <class Sink>
inline error_code forward(bson::cursor& c, bson::encoder<Sink>& out) {
    using bson::element_type;
    using bson::event_kind;
    error_code ec;
    std::string pattern;
    std::string collection;
    while (!c.done()) {
        auto const& e = c.current();
        boost::system::result<void> r;
        switch (e.kind) {
            case event_kind::document_begin: r = out.begin_document(); break;
            case event_kind::document_end: r = out.end_document(); break;
            case event_kind::array_begin: r = out.begin_array(); break;
            case event_kind::array_end: r = out.end_array(); break;
            case event_kind::key: r = out.key(e.text()); break;
            case event_kind::scalar:
                switch (e.type) {
                    case element_type::float64: r = out.float64(e.number()); break;
                    case element_type::int32: r = out.int32(e.int32()); break;
                    case element_type::int64: r = out.int64(e.int64()); break;
                    case element_type::datetime: r = out.datetime(e.int64()); break;
                    case element_type::timestamp: r = out.timestamp(e.timestamp()); break;
                    case element_type::boolean: r = out.boolean(e.boolean()); break;
                    case element_type::null: r = out.null(); break;
                    case element_type::undefined: r = out.undefined(); break;
                    case element_type::min_key: r = out.min_key(); break;
                    case element_type::max_key: r = out.max_key(); break;
                    case element_type::object_id: r = out.object_id(e.object_id()); break;
                    case element_type::decimal128: r = out.decimal128(e.decimal128()); break;
                    default: break;
                }
                break;
            case event_kind::text:
                switch (e.type) {
                    case element_type::string: r = out.string(e.text()); break;
                    case element_type::javascript: r = out.javascript(e.text()); break;
                    case element_type::symbol: r = out.symbol(e.text()); break;
                    default: r = out.begin_code_with_scope(e.text()); break;
                }
                break;
            case event_kind::binary: r = out.binary(e.data, e.subtype); break;
            case event_kind::regex_pattern: pattern = e.text(); break;
            case event_kind::regex_options: {
                // The native regex keeps its options as a set: sort them.
                std::string options(e.text());
                std::ranges::sort(options);
                options.erase(std::ranges::unique(options).begin(), options.end());
                r = out.regex(pattern, options);
                break;
            }
            case event_kind::db_pointer_namespace: collection = e.text(); break;
            case event_kind::db_pointer_id: r = out.db_pointer(collection, e.object_id()); break;
            case event_kind::code_with_scope_begin: break;
            case event_kind::code_with_scope_end: r = out.end_code_with_scope(); break;
        }
        if (!r) {
            return r.error();
        }
        c.next(ec);
        if (ec) {
            return ec;
        }
    }
    return c.error();
}

/** Re-encode one document through the cursor and the encoder. */
inline std::vector<std::byte> reencode(bson::byte_view input, error_code& ec,
                                       bson::parse_options const& options = {}) {
    std::vector<std::byte> out;
    bson::append_sink<std::vector<std::byte>> sink(out);
    bson::encoder<bson::append_sink<std::vector<std::byte>>> enc(sink);
    bson::cursor c(input, ec, options);
    if (ec) {
        return out;
    }
    ec = forward(c, enc);
    if (!ec && !enc.done()) {
        ec = bson::errc::incomplete_document;
    }
    return out;
}

}  // namespace webcpp::test

#endif  // WEBCPP_DATA_FORMATS_BSON_TEST_SUPPORT_HPP
