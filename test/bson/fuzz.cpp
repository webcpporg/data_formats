// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Fuzz entry: the parser (whole and split), the cursor and the views read the
// same bytes and must agree; accepted input keeps every interval inside the
// input and re-encodes canonically; the generic bridge copies canonical
// input exactly; decode_into and project agree on typed destinations; a typed
// parser that read any prefix of the input, then reset, reads a valid
// document exactly. Any disagreement aborts.

#include <webcpp/data_formats/bson/codecs.hpp>
#include "../support/result.hpp"

#include "model.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
using namespace webcpp::test;

// The index was built with the default limits, so recursion stops at max_depth (128).
// NOLINTNEXTLINE(misc-no-recursion)
void within(bson::views::value_view v, bson::byte_view input) {
    auto const bytes = v.element_bytes();
    if (bytes.data() < input.data() || bytes.data() + bytes.size() > input.data() + input.size()) {
        std::abort();
    }
    if (auto members = v.as_document()) {
        for (auto [k, child] : *members) {
            within(child, input);
        }
    } else if (auto elements = v.as_array()) {
        for (auto const child : *elements) {
            within(child, input);
        }
    } else if (auto code = v.as_code_with_scope()) {
        for (auto [k, child] : code->scope) {
            within(child, input);
        }
    }
}

/** decode_into and parse_view with project give the same verdict and value. */
template <class T>
void typed(bson::byte_view input, bson::parse_options const& o, webcpp::wire::project_options m) {
    T direct{};
    error_code a;
    a = webcpp::codecs::decode_into(
            bson::format{
                .limits = o.limits,
                .array_keys = o.array_keys,
                .regex_options = o.regex_options,
                .mapping = m,
            },
            input, direct)
            .error();
    auto doc = bson::parse_view(input, o);
    if (!doc) {
        // A malformed document fails both ways with the reader's code.
        if (!a || a != doc.error().code) {
            std::abort();
        }
        return;
    }
    T projected{};
    error_code b;
    bson::adapters::project(doc->root(), projected, b, m);
    if (a != b || (!a && !(direct == projected))) {
        std::abort();
    }
}

/** Whatever a typed parser read before, reset() makes its next root exact. */
template <class T>
void reused(bson::byte_view input, bson::parse_options const& o, webcpp::wire::project_options m,
            std::vector<std::byte> const& valid, T const& expected) {
    T out{};
    bson::parser_for<T> p(o, &out, m);
    error_code ec;
    auto const half = input.size() / 2;
    auto const n = p.write_some(true, input.first(half), ec);
    if (!ec) {
        p.write_some(false, input.subspan(n), ec);
    }
    p.reset();
    if (p.handler().done()) {
        std::abort();
    }
    p.write_some(false, valid, ec);
    if (ec || !p.done() || !p.handler().done() || !(out == expected)) {
        std::abort();
    }
}

/** Copy accepted input through generic events into the encoder. */
std::vector<std::byte> bridge(bson::byte_view input, bson::parse_options const& o, error_code& ec) {
    std::vector<std::byte> out;
    bson::append_sink<std::vector<std::byte>> sink(out);
    bson::encoder<bson::append_sink<std::vector<std::byte>>> e(sink);
    bson::adapters::event_writer<bson::append_sink<std::vector<std::byte>>> w{e};
    bson::adapters::encoder_visitor<decltype(w)> v{w};
    bson::wire_cursor in(input, ec, o);
    if (!ec) {
        webcpp::wire::drive(in, v, ec);
    }
    if (!ec && !e.done()) {
        std::abort();
    }
    return out;
}

/** A split parse accepts exactly what the whole parse, p, accepts. */
void check_splits(bson::byte_view input, bson::parse_options const& o, outcome const& p) {
    for (std::size_t const k :
         {std::size_t{1}, input.size() / 2, input.size() - (input.empty() ? 0 : 1)}) {
        if (k > input.size()) {
            continue;
        }
        bson::basic_parser<trace_handler> split(o);
        error_code ec;
        auto const n = split.write_some(true, input.first(k), ec);
        if (!ec) {
            split.write_some(false, input.subspan(n), ec);
        }
        bool const ok = !ec && split.done() && split.position() == input.size();
        if (ok != p.ok || (ok && split.handler().trace != p.trace)) {
            std::abort();
        }
    }
}

void check(bson::byte_view input, bson::parse_options const& o) {
    auto const p = via_parser(input, o);
    auto const c = via_cursor(input, o);
    auto const v = via_view(input, o);
    auto const same = [](outcome const& a, outcome const& b) {
        return a.ok == b.ok && a.code == b.code && a.offset == b.offset &&
               (!a.ok || a.trace == b.trace);
    };
    if (!same(p, c) || !same(c, v)) {
        std::abort();
    }
    check_splits(input, o, p);
    if (!p.ok) {
        return;
    }
    auto doc = bson::parse_view(input, o);
    if (!doc || doc->root().encoded_bytes().size() != input.size()) {
        std::abort();
    }
    within(doc->root(), input);
    // Re-encoding is canonical and idempotent.
    error_code ec;
    auto const once = reencode(input, ec, o);
    if (ec) {
        std::abort();
    }
    auto const twice = reencode(once, ec);
    if (ec || twice != once) {
        std::abort();
    }
    bson::parse_options sorted = o;
    sorted.regex_options = bson::regex_option_policy::sorted;
    bool const canonical =
        o.array_keys == bson::array_key_policy::strict && via_cursor(input, sorted).ok;
    if (canonical && !std::ranges::equal(once, input)) {
        std::abort();
    }
    // The generic bridge copies canonical input exactly; it may refuse only
    // what the encoder refuses (unsorted regex options).
    auto const copied = bridge(input, o, ec);
    if (canonical && (ec || !std::ranges::equal(copied, input))) {
        std::abort();
    }
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    if (size > 65536) {
        return 0;
    }
    auto const input = bson::byte_view(reinterpret_cast<std::byte const*>(data), size);
    bson::parse_options o;
    check(input, o);
    typed<model::manifest>(input, o, {.unknown = webcpp::wire::unknown_keys::ignore});
    typed<std::map<std::string, std::int64_t>>(input, o, {});
    static model::manifest const expected{
        .files = {{.name = "a", .size = 1}},
        .tags = {{"k", "v"}},
    };
    static auto const valid = [] {
        error_code ec;
        return test_support::take(webcpp::codecs::encode(bson::format(), expected), ec);
    }();
    reused(input, o, {.unknown = webcpp::wire::unknown_keys::ignore}, valid, expected);
    reused(input, o, webcpp::wire::project_options(), valid, expected);
    o.array_keys = bson::array_key_policy::accept;
    check(input, o);
    typed<model::manifest>(input, o, {});
    return 0;
}
