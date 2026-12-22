// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Shared test helpers: hex input, one text rendering of native events, and
// the same event trace obtained through the cursor, the push parser and the
// views, so that every reader can be compared with the others.

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_COMMON_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_COMMON_HPP

#include <webcpp/data_formats/message_pack.hpp>

#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace test {

namespace mp = webcpp::data_formats::message_pack;
using bytes = std::vector<std::byte>;
using boost::system::error_code;

/** Bytes from hex digit pairs; spaces are ignored. */
inline bytes hex(std::string_view text) {
    bytes out;
    int high = -1;
    for (char const c : text) {
        int v = -1;
        if (c >= '0' && c <= '9') {
            v = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            v = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            v = c - 'A' + 10;
        }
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

/** Lower-case hex of bytes, without separators. */
inline std::string hex_of(mp::byte_view data) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    for (auto const b : data) {
        auto const v = std::to_integer<unsigned>(b);
        out += digits[v >> 4u];
        out += digits[v & 15u];
    }
    return out;
}

/** Concatenate byte strings. */
inline bytes join(bytes a, bytes const& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

/** n copies of one byte. */
inline bytes repeat(std::size_t n, std::uint8_t value) {
    return {n, static_cast<std::byte>(value)};
}

/** The name of a wire format. */
inline char const* name_of(mp::format f) {
    static constexpr std::array<char const*, 36> names{
        "pfix",  "nfix",  "u8",    "u16",   "u32",    "u64",    "i8",     "i16",    "i32",
        "i64",   "nil",   "false", "true",  "f32",    "f64",    "fixstr", "str8",   "str16",
        "str32", "bin8",  "bin16", "bin32", "fixarr", "arr16",  "arr32",  "fixmap", "map16",
        "map32", "fext1", "fext2", "fext4", "fext8",  "fext16", "ext8",   "ext16",  "ext32",
    };
    return names[static_cast<std::size_t>(f)];
}

/** The value of an event as text; the payload is the joined fragments. */
inline std::string value_text(mp::event const& e, mp::byte_view payload) {
    using enum mp::event_kind;
    switch (e.kind) {
        case nil: return "nil";
        case boolean: return (e.bits != 0u) ? "true" : "false";
        case integer:
            return e.negative ? std::to_string(static_cast<std::int64_t>(e.bits))
                              : std::to_string(e.bits);
        case floating: return std::format("f{}:{:x}", static_cast<unsigned>(e.width()), e.bits);
        case str: return "s'" + hex_of(payload) + "'";
        case bin: return "b'" + hex_of(payload) + "'";
        case ext: return "x" + std::to_string(e.ext_type) + "'" + hex_of(payload) + "'";
        case begin_array: return "[" + std::to_string(e.size);
        case end_array: return "]";
        case begin_map: return "{" + std::to_string(e.size);
        case end_map: return "}";
    }
    return "?";
}

/** A logical event: value text, or with the exact format, position, depth and offset. */
inline std::string render(mp::event const& e, mp::byte_view payload, bool exact) {
    if (!exact) {
        return value_text(e, payload);
    }
    constexpr std::string_view where = "rekv";
    std::string out;
    out += where[static_cast<std::size_t>(e.where)];
    out += std::to_string(e.depth);
    out += '@';
    out += std::to_string(e.offset);
    out += ' ';
    out += name_of(e.format);
    out += ':';
    out += value_text(e, payload);
    return out;
}

/** Joins payload fragments into one logical event each. */
struct collector {
    bool exact = true;
    std::vector<std::string> events{};
    std::string pending{};
    std::size_t fragments{};

    void add(mp::event const& e) {
        if (e.kind == mp::event_kind::str || e.kind == mp::event_kind::bin ||
            e.kind == mp::event_kind::ext) {
            ++fragments;
            pending.append(mp::as_text(e.data));
            if (e.partial) {
                return;
            }
            events.push_back(render(e, mp::as_bytes(pending), exact));
            pending.clear();
            return;
        }
        events.push_back(render(e, {}, exact));
    }
};

/** What one reader produced. */
struct trace {
    std::vector<std::string> events{};
    error_code ec{};
    std::size_t offset{};

    bool operator==(trace const&) const = default;
};

/** All events of a cursor. */
inline trace by_cursor(mp::byte_view input, mp::parse_options const& options = mp::parse_options(),
                       mp::framing mode = mp::framing::single, bool exact = true) {
    collector c{.exact = exact};
    mp::cursor in(input, options, mode);
    error_code ec = in.error();
    while (!in.done()) {
        c.add(in.current());
        in.next(ec);
    }
    return {.events = c.events, .ec = ec, .offset = ec ? in.error_offset() : 0};
}

/** A handler that records every native event. */
struct recording_handler {
    collector out{};

    bool on_event(mp::event const& e, error_code& /*unused*/) {
        out.add(e);
        return true;
    }
};

/** All events of a push parser fed in chunks; chunk zero writes the whole input at once.

    Bytes after a complete root are reported as trailing_data at the first
    of them, as the single-root readers report them.
*/
inline trace by_parser(mp::byte_view input, std::size_t chunk = 0,
                       mp::parse_options const& options = mp::parse_options(), bool exact = true) {
    mp::basic_parser<recording_handler> p(options);
    p.handler().out.exact = exact;
    error_code ec;
    std::size_t at = 0;
    if (chunk == 0) {
        at = p.write_some(false, input, ec);
    } else {
        while (!ec && !p.done()) {
            auto const n = (std::min)(chunk, input.size() - at);
            bool const last = at + n == input.size();
            at += p.write_some(!last, input.subspan(at, n), ec);
        }
    }
    if (ec) {
        return {.events = p.handler().out.events, .ec = ec, .offset = p.error_offset()};
    }
    if (at != input.size()) {
        return {.events = p.handler().out.events, .ec = mp::errc::trailing_data, .offset = at};
    }
    return {.events = p.handler().out.events, .ec = {}, .offset = 0};
}

/** Whether two readers agree: the same failure and offset, or the same events. */
inline bool agree(trace const& a, trace const& b) {
    if (a.ec || b.ec) {
        return a.ec == b.ec && a.offset == b.offset;
    }
    return a.events == b.events;
}

/** Synthesize the events of a value from a view, recursively. */
// The recursion follows the nesting of a test's own input, which the parser has accepted under
// its depth budget.
// NOLINTNEXTLINE(misc-no-recursion)
inline void walk(mp::views::value_view v, mp::position where, std::uint32_t depth, collector& out) {
    mp::event e{};
    e.format = v.format();
    e.where = where;
    e.depth = depth;
    e.offset = v.offset();
    e.size = static_cast<std::uint32_t>(v.size());
    switch (v.kind()) {
        case mp::kind::nil: e.kind = mp::event_kind::nil; break;
        case mp::kind::boolean:
            e.kind = mp::event_kind::boolean;
            e.bits = *v.as_bool() ? 1 : 0;
            break;
        case mp::kind::integer:
            e.kind = mp::event_kind::integer;
            e.negative = v.is_negative();
            e.bits = e.negative ? static_cast<std::uint64_t>(*v.as_int64()) : *v.as_uint64();
            break;
        case mp::kind::floating:
            e.kind = mp::event_kind::floating;
            e.bits = v.as_float_bits()->bits;
            break;
        case mp::kind::str: e.kind = mp::event_kind::str; break;
        case mp::kind::bin: e.kind = mp::event_kind::bin; break;
        case mp::kind::ext:
            e.kind = mp::event_kind::ext;
            e.ext_type = v.as_ext()->type;
            break;
        case mp::kind::array: {
            e.kind = mp::event_kind::begin_array;
            out.add(e);
            auto const elements = v.as_array();
            for (auto const child : *elements) {
                walk(child, mp::position::element, depth + 1, out);
            }
            e.kind = mp::event_kind::end_array;
            e.offset = v.offset() + v.encoded_size();
            out.add(e);
            return;
        }
        case mp::kind::map: {
            e.kind = mp::event_kind::begin_map;
            out.add(e);
            auto const pairs = v.as_map();
            for (auto [key, value] : *pairs) {
                walk(key, mp::position::key, depth + 1, out);
                walk(value, mp::position::value, depth + 1, out);
            }
            e.kind = mp::event_kind::end_map;
            e.offset = v.offset() + v.encoded_size();
            out.add(e);
            return;
        }
    }
    e.data = v.payload();
    out.add(e);
}

/** All events of a view index over the whole input. */
inline trace by_view(mp::byte_view input, mp::parse_options const& options = mp::parse_options(),
                     bool exact = true) {
    auto doc = mp::views::parse_view(input, options);
    if (!doc) {
        return {.events = {}, .ec = doc.error().code, .offset = doc.error().offset};
    }
    collector c{.exact = exact};
    walk(doc->root(), mp::position::root, 0, c);
    return {.events = c.events, .ec = {}, .offset = 0};
}

/** Join event texts with spaces. */
inline std::string joined(std::vector<std::string> const& events) {
    std::string out;
    for (auto const& e : events) {
        if (!out.empty()) {
            out += ' ';
        }
        out += e;
    }
    return out;
}

/** Value-level events of the single root in the input, or the error name. */
inline std::string values(mp::byte_view input, mp::parse_options const& options = {}) {
    auto const t = by_cursor(input, options, mp::framing::single, false);
    if (t.ec) {
        return "error:" + t.ec.message() + "@" + std::to_string(t.offset);
    }
    return joined(t.events);
}

/** Exact events of the single root in the input, or the error name. */
inline std::string exact(mp::byte_view input, mp::parse_options const& options = {}) {
    auto const t = by_cursor(input, options, mp::framing::single, true);
    if (t.ec) {
        return "error:" + t.ec.message() + "@" + std::to_string(t.offset);
    }
    return joined(t.events);
}

/** Budgets that never bind, to reach the structural checks. */
/** The failure of a claim that only the remaining bytes refuse on a 64-bit target.

    With unlimited budgets the input budget is SIZE_MAX: where size_t has 32
    bits (wasm32), a root claiming about 2^32 bytes or members cannot fit the
    address space, so the input budget refuses it before the remaining bytes do.
*/
inline std::string_view huge_claim_error() {
    return sizeof(std::size_t) < 8 ? "error:input_limit_exceeded@0" : "error:incomplete@0";
}

/** Budgets that never stop a test input. */
inline mp::parse_options unlimited() {
    mp::parse_options o;
    o.max_depth = 1u << 20u;
    o.max_input_bytes = static_cast<std::size_t>(-1);
    o.max_payload_bytes = static_cast<std::size_t>(-1);
    o.max_items = static_cast<std::size_t>(-1);
    o.max_array_elements = static_cast<std::size_t>(-1);
    o.max_map_pairs = static_cast<std::size_t>(-1);
    return o;
}

/** Encode with a callable that drives an encoder over a byte vector. */
template <class F>
bytes encode(F&& f, mp::encode_options const& options = {}) {
    bytes out;
    mp::append_sink<bytes> const sink(out);
    mp::encoder<mp::append_sink<bytes>> e(sink, options);
    f(e);
    return out;
}

}  // namespace test

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_COMMON_HPP
