// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The push parser: every two-way split, every truncation, one-byte and empty
// writes, suffix consumption, reset, sticky and explicit failures and handler
// failures, with fragments that always join to the logical payload.

#include "fixtures.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson/basic_parser.hpp>

#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace bson = webcpp::data_formats::bson;
using namespace webcpp::test;
using bson::errc;
using parser = bson::basic_parser<trace_handler>;

bson::byte_view part(bytes const& b, std::size_t from, std::size_t to) {
    return bson::byte_view(b).subspan(from, to - from);
}

// Every split point gives the trace of the whole input, and fragments join.
void every_split() {
    for (auto const& input : valid_fixtures()) {
        auto const whole = via_parser(input);
        require(BOOST_TEST(whole.ok));
        for (std::size_t k = 0; k <= input.size(); ++k) {
            parser p({});
            error_code ec;
            auto const first = p.write_some(true, part(input, 0, k), ec);
            BOOST_TEST(!ec);
            BOOST_TEST_EQ(first, k);
            BOOST_TEST_EQ(p.done(), k == input.size());
            if (!p.done()) {
                auto const second = p.write_some(false, part(input, k, input.size()), ec);
                BOOST_TEST(!ec);
                BOOST_TEST_EQ(second, input.size() - k);
            }
            BOOST_TEST(p.done());
            BOOST_TEST_EQ(p.handler().trace, whole.trace);
            BOOST_TEST_EQ(p.position(), input.size());
        }
    }
}

// Every truncation fails at the end of the input with a located error.
void every_truncation() {
    for (auto const& input : valid_fixtures()) {
        for (std::size_t k = 0; k < input.size(); ++k) {
            auto const expected = k < 4 ? errc::incomplete_document : errc::document_overrun;
            parser p({});
            error_code ec;
            p.write_some(false, part(input, 0, k), ec);
            BOOST_TEST(ec == expected);
            BOOST_TEST_EQ(p.error_offset(), 0u);
            // The same truncation announced by a later empty final write.
            parser q({});
            q.write_some(true, part(input, 0, k), ec);
            BOOST_TEST(!ec);
            q.write_some(false, {}, ec);
            BOOST_TEST(ec == expected);
            BOOST_TEST_EQ(q.error_offset(), 0u);
            BOOST_TEST(!q.done());
        }
    }
}

// One byte per write, with empty writes in between, and size callbacks once per value.
void one_byte_writes() {
    for (auto const& input : valid_fixtures()) {
        auto const whole = via_parser(input);
        parser p({});
        error_code ec;
        for (std::size_t i = 0; i < input.size(); ++i) {
            BOOST_TEST_EQ(p.write_some(true, part(input, i, i), ec), 0u);
            BOOST_TEST(!ec);
            BOOST_TEST_EQ(p.write_some(true, part(input, i, i + 1), ec), 1u);
            BOOST_TEST(!ec);
        }
        BOOST_TEST(p.done());
        BOOST_TEST_EQ(p.handler().trace, whole.trace);
        // A completed parser consumes nothing more.
        BOOST_TEST_EQ(p.write_some(false, input, ec), 0u);
        BOOST_TEST(!ec);
        // Size callbacks see each length-prefixed value once, however it was split.
        bson::basic_parser<trace_handler> once({});
        once.write_some(false, input, ec);
        BOOST_TEST_EQ(p.handler().text_sizes, once.handler().text_sizes);
        BOOST_TEST_EQ(p.handler().binary_sizes, once.handler().binary_sizes);
    }
    // The fixture with three binaries, and one with a namespace, code and a symbol.
    auto const fixtures = valid_fixtures();
    error_code ec;
    parser b({});
    b.write_some(false, fixtures[4], ec);
    BOOST_TEST_EQ(b.handler().binary_sizes, 3u);
    parser t({});
    t.write_some(false, fixtures[6], ec);
    BOOST_TEST_EQ(t.handler().text_sizes, 3u);
}

// Fragments are delivered as soon as their bytes arrive. The counter wraps two
// callbacks of the tracing handler: the parser calls a handler's callbacks by
// name, so hiding the base's nonvirtual ones is how a handler extends another.
struct fragment_counter : trace_handler {
    std::size_t parts{};

    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method)
    bool on_string_part(std::string_view s, error_code& ec) {
        ++parts;
        return trace_handler::on_string_part(s, ec);
    }

    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method)
    bool on_key_part(std::string_view s, error_code& ec) {
        ++parts;
        return trace_handler::on_key_part(s, ec);
    }
};

void partial_fragments() {
    auto const input = doc({elem(0x02, "long-key", str("0123456789"))});
    bson::basic_parser<fragment_counter> p({});
    error_code ec;
    for (std::size_t i = 0; i < input.size(); ++i) {
        p.write_some(true, part(input, i, i + 1), ec);
    }
    BOOST_TEST(p.done());
    // Every key and content byte arrives alone as a fragment; the key's 0x00
    // and the string's terminator complete them with empty final fragments.
    BOOST_TEST_EQ(p.handler().parts, 8u + 10u);
    BOOST_TEST_EQ(p.handler().trace, via_parser(input).trace);
}

void interrupted_utf8() {
    // ASCII bytes cannot separate a lead byte from its continuation.
    auto const input = doc({elem(0x02, "q", str("\xc3qrstuvwx\xa9"))});
    parser p({});
    error_code ec;
    p.write_some(true, part(input, 0, 12), ec);
    BOOST_TEST(!ec);
    p.write_some(true, part(input, 12, 20), ec);
    BOOST_TEST(ec == errc::invalid_utf8);
    BOOST_TEST_EQ(p.error_offset(), 11u);
}

// A completed root consumes only its prefix; the caller owns the suffix.
void suffix() {
    for (auto const& input : valid_fixtures()) {
        auto with = input;
        for (char c : std::string_view("xyz")) {
            with.push_back(static_cast<std::byte>(c));
        }
        parser p({});
        error_code ec;
        BOOST_TEST_EQ(p.write_some(true, with, ec), input.size());
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
        BOOST_TEST_EQ(p.write_some(true, with, ec), 0u);
        // Two documents back to back: reset between them.
        auto twice = input;
        twice.insert(twice.end(), input.begin(), input.end());
        parser q({});
        BOOST_TEST_EQ(q.write_some(false, twice, ec), input.size());
        auto const first = q.handler().trace;
        q.reset();
        q.handler().trace.clear();
        BOOST_TEST_EQ(q.write_some(false, part(twice, input.size(), twice.size()), ec),
                      input.size());
        BOOST_TEST(!ec);
        BOOST_TEST_EQ(q.handler().trace, first);
    }
}

// Errors are sticky until reset; reset restores a working parser.
void sticky_and_reset() {
    for (auto const& b : broken_fixtures()) {
        parser p({});
        error_code ec;
        p.write_some(false, b.input, ec);
        BOOST_TEST(ec == b.code);
        BOOST_TEST_EQ(p.error_offset(), b.offset);
        error_code again;
        BOOST_TEST_EQ(p.write_some(false, b.input, again), 0u);
        BOOST_TEST(again == ec);
        BOOST_TEST(p.last_error() == ec);
        p.reset();
        BOOST_TEST(!p.last_error());
        auto const ok = valid_fixtures().front();
        p.write_some(false, ok, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(p.done());
    }
}

// Malformed inputs fail with the same error and offset at every split. A
// root declaring more bytes than the input holds is the exception: until the
// final write, the parser cannot know the input is short, so it may first
// report a malformation inside the prefix it has.
void broken_splits() {
    for (auto const& b : broken_fixtures()) {
        auto const declared = static_cast<std::int64_t>(static_cast<std::int32_t>(
            webcpp::data_formats::bson::detail::load_le<std::uint32_t>(b.input.data())));
        bool const truncated = std::cmp_greater(declared, b.input.size());
        for (std::size_t k = 0; k <= b.input.size(); ++k) {
            parser p({});
            error_code ec;
            auto const n = p.write_some(true, part(b.input, 0, k), ec);
            if (!ec) {
                p.write_some(false, part(b.input, n, b.input.size()), ec);
            }
            BOOST_TEST(ec);
            BOOST_TEST(!p.done());
            if (truncated && ec != b.code) {
                continue;
            }
            BOOST_TEST(ec == b.code);
            BOOST_TEST_EQ(p.error_offset(), b.offset);
        }
        // In one final write the parser agrees with the cursor and the views.
        auto const whole = via_parser(b.input);
        BOOST_TEST(whole.code == b.code);
        BOOST_TEST_EQ(whole.offset, b.offset);
    }
}

/** Parse in two writes split at k; return the error and offset, or the trace. */
outcome split_at(bytes const& input, std::size_t k, bson::parse_options const& o) {
    parser p(o);
    error_code ec;
    auto const n = p.write_some(true, part(input, 0, k), ec);
    if (!ec) {
        p.write_some(false, part(input, n, input.size()), ec);
    }
    outcome r;
    r.ok = !ec && p.done();
    r.code = ec;
    r.offset = ec ? p.error_offset() : 0;
    r.trace = p.handler().trace;
    return r;
}

void array_index_splits() {
    // Split the index 10 at either digit and at its terminator.
    auto const elements = doc({
        elem(0x0a, "0", {}),
        elem(0x0a, "1", {}),
        elem(0x0a, "2", {}),
        elem(0x0a, "3", {}),
        elem(0x0a, "4", {}),
        elem(0x0a, "5", {}),
        elem(0x0a, "6", {}),
        elem(0x0a, "7", {}),
        elem(0x0a, "8", {}),
        elem(0x0a, "9", {}),
        elem(0x0a, "10", {}),
    });
    auto const input = doc({elem(0x04, "a", elements)});
    auto const index = input.size() - 5;
    for (auto const offset : {index, index + 1, index + 2}) {
        auto invalid = input;
        invalid[offset] = std::byte{'x'};
        for (std::size_t k = index; k <= index + 3; ++k) {
            BOOST_TEST(split_at(input, k, {}).ok);
            auto const result = split_at(invalid, k, {});
            BOOST_TEST(result.code == errc::invalid_array_key);
            BOOST_TEST_EQ(result.offset, index);
        }
    }
}

// The array key and regex option policies hold their state across fragments.
void policies_at_every_split() {
    auto const degenerate = doc({
        elem(0x04, "a", doc({elem(0x10, "", i32(1)), elem(0x10, "x9", i32(2))})),
        elem(0x0b, "r", cat({cstr("p"), cstr("xim")})),
    });
    bson::parse_options accept;
    accept.array_keys = bson::array_key_policy::accept;
    bson::parse_options sorted;
    sorted.regex_options = bson::regex_option_policy::sorted;
    auto const ordered = doc({elem(0x0b, "r", cat({cstr("p"), cstr("imsux")}))});
    for (std::size_t k = 0; k <= degenerate.size(); ++k) {
        auto const lenient = split_at(degenerate, k, accept);
        BOOST_TEST(lenient.ok);
        BOOST_TEST_EQ(lenient.trace, R"({ k"a" [ i1 i2 ] k"r" r"p""xim" } )");
        auto const strict = split_at(degenerate, k, {});
        BOOST_TEST(strict.code == errc::invalid_array_key);
        BOOST_TEST_EQ(strict.offset, 12u);
        accept.regex_options = bson::regex_option_policy::sorted;
        auto const unsorted = split_at(degenerate, k, accept);
        accept.regex_options = bson::regex_option_policy::preserve;
        BOOST_TEST(unsorted.code == errc::unsorted_regex_options);
        BOOST_TEST_EQ(unsorted.offset, 31u);
    }
    for (std::size_t k = 0; k <= ordered.size(); ++k) {
        BOOST_TEST(split_at(ordered, k, sorted).ok);
    }
}

// fail() stops the parser with the given code, or handler_error for a clear one.
void explicit_fail() {
    auto const input = valid_fixtures()[3];
    parser p({});
    error_code ec;
    p.write_some(true, part(input, 0, 9), ec);
    p.fail(bson::errc::unsupported_value);
    BOOST_TEST_EQ(p.write_some(false, part(input, 9, input.size()), ec), 0u);
    BOOST_TEST(ec == bson::errc::unsupported_value);
    BOOST_TEST_EQ(p.error_offset(), 9u);
    p.reset();
    p.fail({});
    p.write_some(false, input, ec);
    BOOST_TEST(ec == bson::errc::handler_error);
}

// A handler with on_reset() is told of every reset() and of nothing else, so
// per-root state never leaks into the next root.
struct resetting_handler : trace_handler {
    std::size_t resets{};

    void on_reset() noexcept {
        ++resets;
        trace.clear();
        text.clear();
        pattern.clear();
        collection.clear();
        calls = 0;
    }
};

void reset_notifies_handler() {
    auto const input = valid_fixtures()[3];
    auto const whole = via_parser(input);
    bson::basic_parser<resetting_handler> p({});
    BOOST_TEST_EQ(p.handler().resets, 0u);
    error_code ec;
    p.write_some(true, part(input, 0, 9), ec);
    BOOST_TEST(!ec);
    p.fail(bson::errc::unsupported_value);
    BOOST_TEST_EQ(p.handler().resets, 0u);
    p.reset();
    BOOST_TEST_EQ(p.handler().resets, 1u);
    BOOST_TEST(p.handler().trace.empty());
    p.write_some(false, input, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(p.handler().trace, whole.trace);
    p.reset();
    BOOST_TEST_EQ(p.handler().resets, 2u);
    p.write_some(false, input, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(p.handler().trace, whole.trace);
    // A handler failure, then reset: the next root is traced from the start.
    p.reset();
    p.handler().fail_at = 2;
    p.write_some(false, input, ec);
    BOOST_TEST(ec == errc::unsupported_value);
    p.handler().fail_at = 0;
    p.reset();
    BOOST_TEST_EQ(p.handler().resets, 4u);
    p.write_some(false, input, ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(p.handler().trace, whole.trace);
}

// A handler stops the parser at any callback, with its code or handler_error.
void handler_failure() {
    for (auto const& input : valid_fixtures()) {
        auto const whole = via_parser(input);
        std::size_t const tokens =
            static_cast<std::size_t>(std::count(whole.trace.begin(), whole.trace.end(), ' '));
        for (std::size_t at = 1; at <= tokens; ++at) {
            for (bool const silent : {false, true}) {
                parser p({});
                p.handler().fail_at = at;
                p.handler().fail_silently = silent;
                error_code ec;
                auto const n = p.write_some(false, input, ec);
                BOOST_TEST(ec == (silent ? errc::handler_error : errc::unsupported_value));
                BOOST_TEST(n <= input.size());
                BOOST_TEST(p.error_offset() < input.size());
                BOOST_TEST(!p.done());
                error_code again;
                p.write_some(false, input, again);
                BOOST_TEST(again == ec);
            }
        }
    }
}

// Nesting beyond the inline frames uses the parser's resource.
struct counting final : std::pmr::memory_resource {
    std::size_t allocations{};

private:
    void* do_allocate(std::size_t n, std::size_t a) override {
        ++allocations;
        return std::pmr::new_delete_resource()->allocate(n, a);
    }

    void do_deallocate(void* p, std::size_t n, std::size_t a) override {
        std::pmr::new_delete_resource()->deallocate(p, n, a);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& o) const noexcept override {
        return this == &o;
    }
};

void nesting_resource() {
    bytes deep = doc({});
    for (int i = 0; i < 40; ++i) {
        deep = doc({elem(0x03, "a", deep)});
    }
    counting memory;
    bson::basic_parser<trace_handler> p(&memory, bson::parse_options{});
    error_code ec;
    p.write_some(false, deep, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST(memory.allocations > 0);
    counting none;
    bson::basic_parser<trace_handler> shallow(&none, bson::parse_options{});
    shallow.write_some(false, valid_fixtures()[3], ec);
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(none.allocations, 0u);
}

}  // namespace

int main() {
    every_split();
    every_truncation();
    one_byte_writes();
    partial_fragments();
    interrupted_utf8();
    suffix();
    sticky_and_reset();
    broken_splits();
    policies_at_every_split();
    array_index_splits();
    explicit_fail();
    reset_notifies_handler();
    handler_failure();
    nesting_resource();
    return boost::report_errors();
}
