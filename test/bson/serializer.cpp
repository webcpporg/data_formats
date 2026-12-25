// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The pull serializer: equality with the push encoder for buffers of 1, 2,
// 3, 7 and 4096 bytes; zero capacity; reads before a reset and after
// completion; reuse for two objects; sticky failures from the sizing plan
// and from a source changed between the plan and the write; the plan's
// resource; the throwing overloads.

#include <webcpp/data_formats/bson/codecs.hpp>
#include "../support/result.hpp"

#include "build.hpp"
#include "model.hpp"
#include "support.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory_resource>
#include <string>
#include <vector>

namespace bson = webcpp::data_formats::bson;
namespace wire = webcpp::wire;
using namespace webcpp::test;
using bson::errc;

namespace {

namespace shapes {

/** A large payload and a nested structure. */
struct bundle {
    std::string title;
    std::vector<std::byte> payload;
    std::vector<model::manifest> parts;
    std::map<std::string, std::vector<std::int64_t>> series;
};
BOOST_DESCRIBE_STRUCT(bundle, (), (title, payload, parts, series))

/** One unsigned field. */
struct wide {
    std::uint64_t value{};
};
BOOST_DESCRIBE_STRUCT(wide, (), (value))

/** One text field. */
struct note {
    std::string text;
};
BOOST_DESCRIBE_STRUCT(note, (), (text))

/** Nesting for the depth limit. */
struct deep {
    std::vector<std::vector<std::vector<std::int32_t>>> cube;
};
BOOST_DESCRIBE_STRUCT(deep, (), (cube))

/** One root and 16 arrays cross the encoder's inline frame capacity. */
template <std::size_t Depth>
struct arrays {
    using type = std::array<typename arrays<Depth - 1>::type, 1>;
};

template <>
struct arrays<0> {
    using type = std::int32_t;
};

struct nested {
    arrays<16>::type rows{};
};
BOOST_DESCRIBE_STRUCT(nested, (), (rows))

}  // namespace shapes

/** The reference output: the push encoder over a growable container. */
template <class T>
bytes pushed(T const& value, bson::serialize_options const& options = {}) {
    bytes out;
    bson::append_sink<bytes> sink(out);
    bson::encoder<bson::append_sink<bytes>> e(sink, bson::encode_options{options.limits});
    auto const r = bson::adapters::write(e, value, options.maps);
    BOOST_TEST(r.has_value());
    return out;
}

/** Drain a serializer with a fixed buffer size. */
bytes drain(bson::serializer& sr, std::size_t chunk, error_code& ec) {
    bytes out;
    std::vector<std::byte> buffer(chunk);
    while (!sr.done()) {
        auto const part = sr.read(buffer, ec);
        if (ec) {
            return out;
        }
        BOOST_TEST(!part.empty());
        BOOST_TEST(part.size() <= chunk);
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

shapes::bundle make_bundle() {
    shapes::bundle b;
    b.title = "bundle \xe2\x98\x86";
    b.payload.resize(10000);
    for (std::size_t i = 0; i < b.payload.size(); ++i) {
        b.payload[i] = static_cast<std::byte>(i * 7);
    }
    for (int p = 0; p < 3; ++p) {
        model::manifest m;
        for (int f = 0; f < 4; ++f) {
            m.files.push_back({
                .name = "file-" + std::to_string(p) + "-" + std::to_string(f),
                .size = static_cast<std::uint64_t>((p * 1000) + f),
            });
        }
        m.tags["part"] = std::to_string(p);
        b.parts.push_back(std::move(m));
    }
    b.series["empty"] = {};
    b.series["primes"] = {2, 3, 5, 7, 11, -13};
    return b;
}

template <class T>
void every_buffer_size(T const& value, bson::serialize_options const& options = {}) {
    auto const expected = pushed(value, options);
    for (std::size_t const chunk : {1u, 2u, 3u, 7u, 4096u}) {
        bson::serializer sr;
        sr.reset(&value, options);
        error_code ec;
        auto const out = drain(sr, chunk, ec);
        BOOST_TEST(!ec);
        BOOST_TEST(out == expected);
        // After completion reads succeed and produce nothing.
        std::array<std::byte, 4> more{};
        BOOST_TEST(sr.read(more, ec).empty());
        BOOST_TEST(!ec);
    }
}

void equality() {
    every_buffer_size(model::file_entry{.name = "demo", .size = 42});
    every_buffer_size(
        model::manifest{
            .files = {{.name = "a", .size = 1}, {.name = "b", .size = 2}},
            .tags = {{"k", "v"}, {"j", "w"}},
        },
        {.maps = bson::map_order::bytewise});
    every_buffer_size(make_bundle());
    every_buffer_size(make_bundle(), {.maps = bson::map_order::bytewise});
    every_buffer_size(std::map<std::string, std::string>{});
}

void zero_capacity_and_state() {
    bson::serializer sr;
    error_code ec;
    std::array<std::byte, 8> buffer{};
    // Nothing is bound yet.
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == errc::invalid_state);
    BOOST_TEST(!sr.done());
    model::file_entry const value{.name = "demo", .size = 42};
    sr.reset(&value);
    BOOST_TEST(sr.read(std::span<std::byte>{}, ec).empty());
    BOOST_TEST(ec == wire::errc::insufficient_buffer);
    // Zero capacity makes no progress and leaves the serializer usable.
    BOOST_TEST(drain(sr, 5, ec) == pushed(value));
    BOOST_TEST(!ec);
    // Character buffers too.
    sr.reset(&value);
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload under test takes an array
    char text[64];
    auto const chars = sr.read(text, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(sr.done());
    BOOST_TEST_EQ(to_hex(bson::as_bytes(chars)), to_hex(pushed(value)));
    // A null source unbinds.
    sr.reset(static_cast<model::file_entry const*>(nullptr));
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == errc::invalid_state);
}

void reuse() {
    bson::serializer sr;
    model::file_entry const first{.name = "one", .size = 1};
    model::manifest const second{.files = {{.name = "two", .size = 2}}, .tags = {}};
    sr.reset(&first);
    error_code ec;
    BOOST_TEST(drain(sr, 3, ec) == pushed(first));
    sr.reset(&second);
    BOOST_TEST(drain(sr, 3, ec) == pushed(second));
    BOOST_TEST(!ec);
    // Reset abandons output in progress.
    sr.reset(&first);
    std::array<std::byte, 5> buffer{};
    BOOST_TEST_EQ(sr.read(buffer, ec).size(), 5u);
    sr.reset(&second);
    BOOST_TEST(drain(sr, 4096, ec) == pushed(second));
}

template <class T>
void sticky(T const& value, bson::errc why, bson::serialize_options const& options = {}) {
    bson::serializer sr;
    sr.reset(&value, options);
    error_code ec;
    std::array<std::byte, 4096> buffer{};
    // The plan fails before the first byte.
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == why);
    BOOST_TEST(sr.read(buffer, ec).empty());
    BOOST_TEST(ec == why);
    BOOST_TEST(!sr.done());
    error_code direct;
    BOOST_TEST(test_support::take(webcpp::codecs::encode(
                                      bson::format{
                                          .limits = options.limits,
                                          .maps = options.maps,
                                          .resource = options.resource,
                                      },
                                      value),
                                  direct)
                   .empty());
    if (why == bson::errc::document_too_large) {
        BOOST_TEST(direct == webcpp::codecs::error::input_too_long);
    } else {
        BOOST_TEST(direct == why);
    }
}

void failures() {
    sticky(shapes::wide{std::uint64_t{1} << 63U}, errc::unsupported_value);
    sticky(shapes::note{"\xc3\x28"}, errc::invalid_utf8);
    sticky(std::map<std::string, int>{{std::string("a\0", 2), 1}}, errc::embedded_null);
    sticky(
        model::manifest{
            .files = {{.name = "a", .size = 1}},
            .tags = {{std::string("t\0", 2), "v"}},
        },
        errc::embedded_null);
    bson::limits small;
    small.max_document_size = 20;
    sticky(model::file_entry{.name = "a long enough name", .size = 1}, errc::document_too_large,
           {.limits = small});
    bson::limits shallow;
    shallow.max_depth = 3;
    sticky(shapes::deep{{{{1}}}}, errc::depth_limit_exceeded, {.limits = shallow});
    bson::limits few;
    few.max_elements = 1;
    sticky(model::file_entry{.name = "a", .size = 1}, errc::element_limit_exceeded,
           {.limits = few});
    // A failure persists until reset, which recovers.
    bson::serializer sr;
    shapes::wide const bad{std::uint64_t{1} << 63U};
    sr.reset(&bad);
    error_code ec;
    std::array<std::byte, 16> buffer{};
    sr.read(buffer, ec);
    BOOST_TEST(ec == errc::unsupported_value);
    model::file_entry const good{.name = "ok", .size = 2};
    sr.reset(&good);
    BOOST_TEST(drain(sr, 16, ec) == pushed(good));
    BOOST_TEST(!ec);
}

void changed_source() {
    // The source must stay unchanged: a change between the plan and the
    // write is detected when the document closes, never written as a wrong length.
    shapes::note value{"short"};
    bson::serializer sr;
    sr.reset(&value);
    error_code ec;
    std::array<std::byte, 1> one{};
    BOOST_TEST_EQ(sr.read(one, ec).size(), 1u);
    value.text = "a much longer text";
    bytes rest;
    while (!sr.done() && !ec) {
        auto const part = sr.read(one, ec);
        rest.insert(rest.end(), part.begin(), part.end());
    }
    BOOST_TEST(ec == errc::invalid_state);
    BOOST_TEST(!sr.done());
}

/** Count the bytes a resource hands out. */
class counting_resource : public std::pmr::memory_resource {
    std::pmr::memory_resource* upstream_ = std::pmr::new_delete_resource();

    void* do_allocate(std::size_t n, std::size_t align) override {
        allocated += n;
        ++calls;
        return upstream_->allocate(n, align);
    }

    void do_deallocate(void* p, std::size_t n, std::size_t align) override {
        upstream_->deallocate(p, n, align);
    }

    [[nodiscard]] bool do_is_equal(memory_resource const& other) const noexcept override {
        return this == &other;
    }

public:
    std::size_t allocated{};
    std::size_t calls{};
};

void planned_size() {
    auto const value = make_bundle();
    std::size_t planned = 0;
    bson::serializer sr;
    sr.reset(&value, {.planned_size = &planned});
    BOOST_TEST_EQ(planned, 0u);
    error_code ec;
    std::array<std::byte, 3> first{};
    BOOST_TEST_EQ(sr.read(first, ec).size(), 3u);
    // Known after the first read, before the rest is produced.
    BOOST_TEST_EQ(planned, pushed(value).size());
    std::size_t reported = 0;
    auto const out = test_support::take(
        webcpp::codecs::encode(bson::format{.planned_size = &reported}, value), ec);
    BOOST_TEST_EQ(reported, out.size());
    BOOST_TEST(out == pushed(value));
}

void complete_output_resource() {
    // A shallow value with many siblings needs a plan for forward-only
    // output, but a preflighted contiguous result can patch lengths in place.
    auto const value = make_bundle();
    auto const expected = pushed(value);
    counting_resource resource;
    std::size_t size = 0;
    bson::format const fmt{.resource = &resource, .planned_size = &size};
    error_code ec;
    auto const out = test_support::take(webcpp::codecs::encode(fmt, value), ec);
    BOOST_TEST(!ec);
    BOOST_TEST(out == expected);
    BOOST_TEST_EQ(size, expected.size());
    BOOST_TEST_EQ(resource.calls, 0u);
}

void sizing_resource() {
    // Counting must leave the caller's arena available for the writing pass.
    shapes::nested const value{};
    counting_resource resource;
    std::size_t planned = 0;
    bson::format const fmt{.resource = &resource, .planned_size = &planned};
    auto const size = webcpp::codecs::encoded_size(fmt, value);
    BOOST_TEST(size > 0u);
    BOOST_TEST_EQ(planned, 0u);
    BOOST_TEST_EQ(resource.calls, 0u);

    auto const out = webcpp::codecs::encode(fmt, value);
    BOOST_TEST(out && out->size() == size);
    BOOST_TEST_EQ(planned, size);
    BOOST_TEST(resource.calls > 0u);
}

void plan_resource() {
    counting_resource resource;
    auto const value = make_bundle();
    bson::serializer sr;
    sr.reset(&value, {.resource = &resource});
    error_code ec;
    auto const out = drain(sr, 64, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(out == pushed(value));
    // The length table came from the caller's resource: one entry per container.
    BOOST_TEST(resource.calls > 0u);
    BOOST_TEST(resource.allocated >= sizeof(std::uint32_t) * 25);
}

void throwing() {
#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
    bson::serializer sr;
    shapes::wide const bad{std::uint64_t{1} << 63U};
    sr.reset(&bad);
    std::array<std::byte, 8> buffer{};
    bool thrown = false;
    try {
        static_cast<void>(sr.read(buffer));
    } catch (boost::system::system_error const& e) {
        thrown = e.code() == errc::unsupported_value;
    }
    BOOST_TEST(thrown);
    model::file_entry const good{.name = "ok", .size = 2};
    sr.reset(&good);
    bytes out;
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): the overload under test takes an array
    char chunk[3];
    while (!sr.done()) {
        auto const part = sr.read(chunk);
        auto const b = bson::as_bytes(part);
        out.insert(out.end(), b.begin(), b.end());
    }
    BOOST_TEST(out == pushed(good));
    BOOST_TEST(test_support::octets(webcpp::codecs::encode(bson::format(), good).value()) ==
               pushed(good));
    thrown = false;
    try {
        static_cast<void>(
            test_support::octets(webcpp::codecs::encode(bson::format(), bad).value()));
    } catch (boost::system::system_error const& e) {
        thrown = e.code() == errc::unsupported_value;
    }
    BOOST_TEST(thrown);
#endif
}

}  // namespace

int main() {
    equality();
    zero_capacity_and_state();
    reuse();
    failures();
    changed_source();
    planned_size();
    complete_output_resource();
    sizing_resource();
    plan_resource();
    throwing();
    return boost::report_errors();
}
