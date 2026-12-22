// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// A libFuzzer entry: the parser (whole and split), the cursor and the views
// read the same bytes and must agree on acceptance, events, errors and
// offsets; every indexed value must lie inside the input. Typed reading
// into several destinations must agree too. Codecs, parser_for split at
// several points and a cursor driving the typed reader report the same
// outcome. Compare offsets where available and project the same value.
// Any disagreement aborts.

#include "model.hpp"

#include <cstdint>
#include <cstdlib>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace test;

void check(bool ok) {
    if (!ok) {
        std::abort();
    }
}

// The recursion follows the nesting of a document, which the parse limits bound.
// NOLINTNEXTLINE(misc-no-recursion)
std::size_t walk(ub::views::value_view v, ub::byte_view in) {
    auto const r = v.source_range();
    check(r.begin <= r.end && r.end <= in.size());
    check(v.encoded_bytes().data() == in.data() + r.begin);
    std::size_t n = 1;
    if (auto a = v.as_array()) {
        std::size_t count = 0;
        for (auto const e : *a) {
            n += walk(e, in);
            ++count;
        }
        check(count == a->size());
    } else if (auto o = v.as_object()) {
        std::size_t count = 0;
        for (auto [k, e] : *o) {
            check(ub::detail::check_utf8(ub::as_bytes(k)) == ub::detail::no_error);
            n += walk(e, in);
            ++count;
        }
        check(count == o->size());
    } else if (v.is_high_precision()) {
        (void)v.as_integer<std::int64_t>();
        check(ub::detail::check_number(*v.as_high_precision()) == ub::detail::no_error);
    } else if (v.is_integer()) {
        (void)v.as_integer<std::uint8_t>();
    }
    return n;
}

/** Typed reading agrees on acceptance, values, errors and their offsets. */
template <class T>
void typed_agreement(ub::byte_view in, ub::parse_options const& o) {
    auto const p = read_parse<T>(in, o);
    auto const c = read_cursor<T>(in, o);
    auto const v = read_view<T>(in, o);
    check(p.error == c.error);
    check(!p.error == !v.error);
    if (!p.error) {
        check(p.value == c.value && p.value == v.value);
    }
    // Splitting never changes the outcome: a refused fragment is reported
    // only once its value is known to be well formed, as the cursor does.
    auto const whole = read_split<T>(in, 0, o);
    check(whole.error == p.error);
    if (p.error) {
        check(whole.offset == c.offset);
    }
    for (auto const k : {in.size() / 3, in.size() / 2, in.size() - (in.size() / 4)}) {
        auto const s = read_split<T>(in, k, o);
        check(s.error == p.error);
        if (p.error) {
            check(s.offset == whole.offset);
        } else {
            check(s.value == p.value);
        }
    }
}

}  // namespace

// LibFuzzer requires this ABI spelling.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size > 65536) {
        return 0;
    }
    auto const in = std::as_bytes(std::span(data, size));
    ub::parse_options small;
    small.limits.max_values = 4096;
    small.limits.max_depth = 32;
    auto const p = parse_whole(in, small);
    auto const k = cursor_whole(in, small);
    auto const v = view_whole(in, small);
    // The cursor and the views share framing: one root, then only no-op bytes.
    check(k.error == v.error && k.offset == v.offset);
    if (!k.error) {
        check(k.trace == v.trace);
    }
    // The parser stops after one root and leaves any suffix to its caller.
    if (k.error == ub::errc::trailing_data) {
        check(!p.error && p.trace == k.trace);
    } else {
        check(p.error == k.error && p.offset == k.offset && p.trace == k.trace);
    }
    // Fragmentation never changes the outcome.
    parser split(small);
    code ec;
    auto const half = size / 2;
    auto n = split.write_some(true, in.first(half), ec);
    if (!ec && !split.done()) {
        n += split.write_some(false, in.subspan(half), ec);
    }
    check(ec == p.error && split.handler().t.str() == p.trace);
    if (!ec) {
        check(n == p.consumed);
    }
    // The recorder's own invariants (fragment bookkeeping) held.
    check(support_ok());
    // Every indexed value lies inside the input.
    if (!v.error) {
        auto doc = ub::parse_view(in, small);
        check(doc.has_value());
        check(walk(doc->root(), in) >= 1);
    }
    // Typed reading agrees across every input path and every split.
    typed_agreement<model::manifest>(in, small);
    typed_agreement<std::vector<std::byte>>(in, small);
    typed_agreement<std::map<std::string, std::vector<std::int64_t>>>(in, small);
    typed_agreement<std::vector<std::string>>(in, small);
    return 0;
}
