// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/serializer.hpp>

#include "bookkeeping.hpp"

#include <boost/core/lightweight_test.hpp>
#include <boost/system/system_error.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace be = webcpp::data_formats::bencode;
using boost::system::error_code;
using namespace std::literals;

namespace {

namespace application {

struct message {
    std::string payload;
    std::size_t* calls;
};

// A move-only cursor mixes borrowed bytes, formatted integers and exact decimals.
auto bencode_cursor(message const& data) {
    return [&data, step = std::make_unique<unsigned>()](auto& out) mutable -> be::result<void> {
        ++*data.calls;
        switch ((*step)++) {
            case 0: return out.begin_object();
            case 1: return out.key("a");
            case 2: return out.begin_array();
            case 3: return out.integer(std::numeric_limits<std::int64_t>::min());
            case 4: return out.integer(std::numeric_limits<std::uint64_t>::max());
            case 5: return out.integer("-1844674407370955161600000000");
            case 6: return out.end_array();
            case 7: return out.key("z");
            case 8: return out.bytes(be::as_bytes(data.payload));
            default: return out.end_object();
        }
    };
}

enum class fault { idle, twice, rejected, swallowed, interrupted };

auto bencode_cursor(fault problem) {
    return [problem, step = 0](auto& writer) mutable -> be::result<void> {
        if (step++ == 0) {
            return writer.begin_array();
        }
        switch (problem) {
            case fault::idle: return {};
            case fault::twice:
                if (auto r = writer.integer(1); !r) {
                    return r;
                }
                return writer.integer(2);
            case fault::rejected: return be::fail(be::errc::sink_error);
            case fault::swallowed: (void)writer.integer("01"); return {};
            case fault::interrupted: return writer.finish();
        }
        return be::fail(be::errc::invalid_state);
    };
}

struct bad_cursor {};

// Only the concept checks name it.
[[maybe_unused]] auto bencode_cursor(bad_cursor const& /*unused*/) {
    return [](auto&) {};
}

struct bad_sink {
    static std::size_t write(be::byte_view part) { return part.size(); }
};

#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
struct exception_source {
    bool bind;
};

auto bencode_cursor(exception_source const& in) {
    // An exception of no standard type shows that the serializer lets any exception through.
    if (in.bind) {
        // NOLINTNEXTLINE(bugprone-std-exception-baseclass)
        throw 42;
    }
    return [](auto& out) -> be::result<void> {
        (void)out.bytes(be::as_bytes("discard"));
        // NOLINTNEXTLINE(bugprone-std-exception-baseclass)
        throw 43;
    };
}
#endif

}  // namespace application

}  // namespace

static_assert(be::serializable<application::message>);
static_assert(!be::serializable<application::bad_cursor>);
static_assert(!be::serializable<bool>);
static_assert(!be::byte_sink_for<application::bad_sink>);
static_assert(!std::is_move_constructible_v<be::serializer>);
static_assert(!std::is_copy_constructible_v<be::serializer>);

namespace {

bool failed(be::result<void> const& r, be::errc reason) {
    return !r && r.error().code == reason;
}

void sequence() {
    be::count_sink sink;
    be::encoder out(sink);
    BOOST_TEST(failed(out.finish(), be::errc::incomplete_document));
    BOOST_TEST(failed(out.begin_array(), be::errc::incomplete_document));
    out.reset();
    BOOST_TEST(failed(out.end_object(), be::errc::invalid_state));
    out.reset();
    BOOST_TEST(failed(out.key("k"), be::errc::invalid_state));
    out.reset();
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(failed(out.integer(1), be::errc::invalid_dictionary_key));
    out.reset();
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("k").has_value());
    BOOST_TEST(failed(out.end_object(), be::errc::invalid_state));
    out.reset();
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("k").has_value());
    BOOST_TEST(failed(out.key("m"), be::errc::invalid_state));
    out.reset();
    BOOST_TEST(out.begin_array().has_value());
    BOOST_TEST(failed(out.end_object(), be::errc::invalid_state));
    out.reset();
    BOOST_TEST(out.begin_array().has_value());
    BOOST_TEST(failed(out.finish(), be::errc::incomplete_document));
    out.reset();
    BOOST_TEST(out.integer(0).has_value());
    BOOST_TEST(out.finish().has_value() && out.finish().has_value() && out.done());
    BOOST_TEST(failed(out.bytes({}), be::errc::trailing_data));
    BOOST_TEST(!out.done() && out.bytes_written() == 3);
    for (auto const invalid : {""sv, "-"sv, "-0"sv, "+1"sv, "00"sv, "-01"sv, "1\0"sv, "1e"sv}) {
        out.reset();
        BOOST_TEST(failed(out.integer(invalid), be::errc::invalid_integer));
        BOOST_TEST(failed(out.integer(0), be::errc::invalid_integer));
        BOOST_TEST(out.bytes_written() == 0);
    }
}

void ordered_keys() {
    std::array<std::byte, 2> workspace{};
    std::array<std::byte, 64> target{};
    be::span_sink sink(target);
    be::encoder out(sink, be::serialize_options(), be::encoder_workspace{workspace});
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("").has_value());
    BOOST_TEST(out.bytes({}).has_value());
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload that keeps the array's length
    char key[] = "\x7f";
    BOOST_TEST(out.key(key).has_value());
    key[0] = '\xff';  // A push call must already have saved the key.
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("a").has_value());
    BOOST_TEST(out.integer(-7).has_value());
    BOOST_TEST(out.end_object().has_value());
    BOOST_TEST(out.key("\x80").has_value());
    BOOST_TEST(out.begin_array().has_value());
    BOOST_TEST(out.end_array().has_value());
    BOOST_TEST(out.end_object().has_value());
    BOOST_TEST(out.finish().has_value());
    auto const expected =
        "d0:0:1:\x7f"
        "d1:ai-7ee1:\x80"
        "lee"sv;
    BOOST_TEST(std::string_view(reinterpret_cast<char*>(target.data()), sink.bytes_written()) ==
               expected);
    out.reset();
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("k").has_value());
    BOOST_TEST(out.integer(0).has_value());
    BOOST_TEST(failed(out.key("k"), be::errc::duplicate_dictionary_key));
    BOOST_TEST(failed(out.finish(), be::errc::duplicate_dictionary_key));
    out.reset();
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("k").has_value());
    BOOST_TEST(out.integer(0).has_value());
    BOOST_TEST(failed(out.key("j"), be::errc::unordered_dictionary_keys));
    out.reset();
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("ab").has_value());
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(failed(out.key("c"), be::errc::workspace_exhausted));
    BOOST_TEST(out.bytes_written() == 6);
}

// Counts every request, a standard container's own block (bookkeeping.hpp)
// in requests and apart from it in blocks.
struct counted final : std::pmr::memory_resource {
    std::size_t requests{}, blocks{};

private:
    void* do_allocate(std::size_t n, std::size_t alignment) override {
        ++requests;
        if (!be::test::is_bookkeeping(n, alignment)) {
            ++blocks;
        }
        return std::pmr::new_delete_resource()->allocate(n, alignment);
    }

    void do_deallocate(void* p, std::size_t n, std::size_t alignment) override {
        std::pmr::new_delete_resource()->deallocate(p, n, alignment);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& other) const noexcept override {
        return this == &other;
    }
};

std::string_view written(std::span<std::byte const> target, be::span_sink const& sink) {
    return {reinterpret_cast<char const*>(target.data()), sink.bytes_written()};
}

// An encoder over a workspace, and a serializer before its first key,
// request nothing of any resource, the default one included, and throw
// nothing. The checked iterators of MSVC's debug library allocate whenever
// a standard container is built, so neither builds one up front.
void fixed_storage() {
    counted memory;
    auto* const previous = std::pmr::set_default_resource(&memory);
    std::array<std::byte, 3> workspace{};
    std::array<std::byte, 32> target{};
    be::span_sink sink(target);
    bool accepted{};
    bool exhausted{};
    {
        be::encoder out(sink, be::serialize_options(), be::encoder_workspace{workspace});
        accepted = out.begin_object().has_value() && out.key("ab").has_value() &&
                   out.begin_object().has_value() && out.key("c").has_value() &&
                   out.integer(1).has_value() && out.end_object().has_value() &&
                   out.end_object().has_value() && out.finish().has_value() && out.done();
        out.reset();
        exhausted = out.begin_object().has_value() &&
                    failed(out.key("abcd"), be::errc::workspace_exhausted);
        be::serializer const unbound;
        accepted = accepted && !unbound.done();
    }
    std::pmr::set_default_resource(previous);
    BOOST_TEST(accepted && exhausted);
    BOOST_TEST(written(target, sink) == "d2:abd1:ci1eeed");
    BOOST_TEST_EQ(memory.requests, 0U);
}

// A growable encoder requests nothing before its first nonempty key, so a
// keyless document needs no storage even from a resource that refuses all.
void lazy_keys() {
    std::array<std::byte, 32> target{};
    be::span_sink sink(target);
    be::encoder out(sink, be::serialize_options(), std::pmr::null_memory_resource());
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(out.key("").has_value());
    BOOST_TEST(out.begin_array().has_value());
    BOOST_TEST(out.integer(7).has_value());
    BOOST_TEST(out.end_array().has_value());
    BOOST_TEST(out.end_object().has_value());
    BOOST_TEST(out.finish().has_value());
    BOOST_TEST(written(target, sink) == "d0:li7eee");
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    out.reset();
    BOOST_TEST(out.begin_object().has_value());
    BOOST_TEST(failed(out.key("k"), be::errc::allocation_failure));
    BOOST_TEST(failed(out.integer(1), be::errc::allocation_failure));
    out.reset();
    BOOST_TEST(out.integer(1).has_value() && out.finish().has_value());
#endif

    counted memory;
    std::array<std::byte, 32> second{};
    be::span_sink grown_sink(second);
    be::encoder grown(grown_sink, be::serialize_options(), &memory);
    BOOST_TEST(grown.begin_object().has_value() && grown.key("").has_value());
    BOOST_TEST(grown.integer(0).has_value());
    BOOST_TEST_EQ(memory.requests, 0U);
    BOOST_TEST(grown.key("k").has_value() && grown.integer(1).has_value());
    BOOST_TEST(grown.end_object().has_value() && grown.finish().has_value());
    BOOST_TEST_EQ(memory.blocks, 1U);
    BOOST_TEST(written(second, grown_sink) == "d0:i0e1:ki1ee");
}

void limits_and_sinks() {
    // The prefix fits, but the all-or-error sink cannot accept the payload.
    std::array target{std::byte{0}, std::byte{0}, std::byte{42}};
    be::span_sink sink(target);
    be::encoder out(sink);
    auto const r = out.bytes(be::as_bytes("abc"));
    if (!BOOST_TEST(failed(r, be::errc::insufficient_buffer))) {
        return;
    }
    BOOST_TEST(r.error().offset.value == 2);
    BOOST_TEST(target[0] == std::byte{'3'} && target[1] == std::byte{':'} &&
               target[2] == std::byte{42});
    BOOST_TEST(failed(out.end_object(), be::errc::insufficient_buffer));
    BOOST_TEST(failed(out.finish(), be::errc::insufficient_buffer));
    BOOST_TEST(out.bytes_written() == 2 && sink.bytes_written() == 2);
    out.reset();
    BOOST_TEST(out.bytes_written() == 0 && sink.bytes_written() == 2);

    be::count_sink counter;
    be::encoder<be::count_sink, 1> writer(counter);
    be::serialize_options options;
    options.limits.max_output_size = 4;
    writer.reset(options);
    BOOST_TEST(failed(writer.bytes(be::as_bytes("abc")), be::errc::output_limit_exceeded));
    writer.reset();
    BOOST_TEST(failed(writer.integer(100), be::errc::output_limit_exceeded));
    BOOST_TEST(counter.bytes_written() == 0);
    writer.reset({});
    BOOST_TEST(writer.begin_array().has_value());
    BOOST_TEST(failed(writer.begin_array(), be::errc::workspace_exhausted));
    options.limits.max_depth = 1;
    writer.reset(options);
    BOOST_TEST(writer.begin_array().has_value());
    BOOST_TEST(failed(writer.begin_object(), be::errc::depth_limit_exceeded));
    options.limits.max_array_elements = 0;
    writer.reset(options);
    BOOST_TEST(writer.begin_array().has_value());
    BOOST_TEST(failed(writer.integer(1), be::errc::element_limit_exceeded));
    options.limits.max_dictionary_entries = 0;
    writer.reset(options);
    BOOST_TEST(writer.begin_object().has_value());
    BOOST_TEST(failed(writer.key(""), be::errc::element_limit_exceeded));
    options = {};
    options.limits.max_integer_digits = 1;
    options.limits.max_length_digits = 1;
    options.limits.max_key_bytes = 1;
    writer.reset(options);
    BOOST_TEST(writer.integer(-9).has_value());
    writer.reset();
    BOOST_TEST(failed(writer.integer(-10), be::errc::digit_limit_exceeded));
    writer.reset();
    BOOST_TEST(failed(writer.bytes(be::as_bytes("0123456789")), be::errc::digit_limit_exceeded));
    writer.reset();
    BOOST_TEST(writer.begin_object().has_value());
    BOOST_TEST(failed(writer.key("zz"), be::errc::size_limit_exceeded));
    options.limits.max_string_size = 1;
    options.limits.max_tokens = 1;
    writer.reset(options);
    BOOST_TEST(failed(writer.bytes(be::as_bytes("12")), be::errc::size_limit_exceeded));
    writer.reset();
    BOOST_TEST(writer.begin_array().has_value());
    BOOST_TEST(writer.end_array().has_value());
    writer.reset();
    BOOST_TEST(writer.begin_array().has_value());
    BOOST_TEST(failed(writer.integer(1), be::errc::token_limit_exceeded));
}

void pull() {
    constexpr auto expected =
        "d1:ali-9223372036854775808ei18446744073709551615e"
        "i-1844674407370955161600000000ee1:z12:abcdefghij\0\xff"
        "e"sv;
    std::size_t calls{};
    application::message const source{.payload = "abcdefghij\0\xff"s, .calls = &calls};
    be::serializer sr;
    error_code ec;
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): read() takes the array's capacity from its type
    char buf[128];
    BOOST_TEST(sr.read(buf, ec).empty() && ec == be::errc::invalid_state);
    sr.reset(&source);
    BOOST_TEST(sr.read(buf, 0, ec).empty() && ec == be::errc::insufficient_buffer);
    BOOST_TEST(sr.read(nullptr, 1, ec).empty() && ec == be::errc::invalid_argument);
    BOOST_TEST(calls == 0 && !sr.done());
    for (std::size_t capacity = 1; capacity <= sizeof(buf); ++capacity) {
        calls = 0;
        sr.reset(&source);
        std::string bytes;
        while (!sr.done()) {
            auto const chunk = sr.read(buf, capacity, ec);
            if (!BOOST_TEST(!ec && !chunk.empty() && chunk.size() <= capacity &&
                            chunk.data() == buf &&
                            bytes.size() + chunk.size() <= expected.size())) {
                return;
            }
            bytes.append(chunk);
            BOOST_TEST(sr.done() == (bytes.size() == expected.size()));
        }
        BOOST_TEST(bytes == expected && calls == 10);
        BOOST_TEST(sr.read(buf, ec).empty() && !ec && calls == 10);
    }
    // Rebinding discards a partially delivered payload without touching it again.
    {
        // A second source object with the same value.
        // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
        auto const discarded = source;
        sr.reset(&discarded);
        auto const n = expected.size() - 2;
        BOOST_TEST(sr.read(buf, n, ec) == expected.substr(0, n) && !ec && !sr.done());
        sr.reset(&source);
    }
    BOOST_TEST(sr.read(buf, ec) == expected && !ec && sr.done());
    sr.reset(static_cast<application::message const*>(nullptr));
    BOOST_TEST(!sr.done() && sr.read(buf, ec).empty() && ec == be::errc::invalid_state);
    be::serialize_options options;
    options.limits.max_output_size = expected.size() - 1;
    sr.reset(&source, options);
    BOOST_TEST(sr.read(buf, ec).empty() && ec == be::errc::output_limit_exceeded);
    BOOST_TEST(sr.read(buf, ec).empty() && ec == be::errc::output_limit_exceeded);
    sr.reset(&source);
    BOOST_TEST(sr.read(buf, ec) == expected && !ec);
}

void faulty_cursors() {
    using application::fault;
    error_code ec;
    be::serializer sr;
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): read() takes the array's capacity from its type
    char one[1];
    auto const check = [&](fault scenario, be::errc expected) {
        sr.reset(&scenario);
        BOOST_TEST(sr.read(one, ec) == "l" && !ec);
        BOOST_TEST(sr.read(one, ec).empty() && ec == expected && !sr.done());
        BOOST_TEST(sr.read(one, ec).empty() && ec == expected && !sr.done());
    };
    check(fault::idle, be::errc::invalid_state);
    check(fault::twice, be::errc::invalid_state);
    check(fault::rejected, be::errc::sink_error);
    check(fault::swallowed, be::errc::invalid_integer);
    check(fault::interrupted, be::errc::incomplete_document);
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    try {
        (void)sr.read(one);
        BOOST_ERROR("expected a throwing read to preserve the first error");
    } catch (boost::system::system_error const& e) {
        BOOST_TEST(e.code() == be::errc::incomplete_document);
    }
    const auto live = fault::rejected;
    sr.reset(&live);
    application::exception_source bad{true};
    BOOST_TEST_THROWS(sr.reset(&bad), int);
    BOOST_TEST(sr.read(one) == "l");
    bad.bind = false;
    sr.reset(&bad);
    BOOST_TEST_THROWS((void)sr.read(one, ec), int);
    BOOST_TEST(sr.read(one, ec).empty() && ec == be::errc::invalid_state);
#endif
}

}  // namespace

int main() {
    sequence();
    ordered_keys();
    fixed_storage();
    lazy_keys();
    limits_and_sinks();
    pull();
    faulty_cursors();
    return boost::report_errors();
}
