// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Allocation witness: every form of the global operator new is counted, and so
// is every block of the default memory resource, which a debug MSVC build
// (/MDd) takes from the standard library's DLL, out of the replaced operators'
// sight. The cursor, the parser, views over caller or arena storage, and the
// encoder in its general profile allocate nothing; hostile counts allocate
// nothing.

#include "support/bookkeeping.hpp"
#include "support/common.hpp"

#include <boost/core/lightweight_test.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <memory_resource>
#include <new>
#ifdef _WIN32
#include <malloc.h>
#endif

namespace {
// The allocations this program has made: mutable global state, the one place where the replaced
// operators below can record what they see.
std::size_t allocations = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Aligned memory for the replaced operators. std::aligned_alloc is missing from MSVC, whose
// _aligned_malloc blocks only _aligned_free releases.
void* allocate_aligned(std::size_t n, std::size_t alignment) noexcept {
    n = (std::max)(n, std::size_t{1});
    alignment = (std::max)(alignment, alignof(void*));
#ifdef _WIN32
    return _aligned_malloc(n, alignment);
#else
    if (n > std::numeric_limits<std::size_t>::max() - (alignment - 1)) {
        return nullptr;
    }
    return std::aligned_alloc(alignment, (n + alignment - 1) / alignment * alignment);
#endif
}

void free_aligned(void* p) noexcept {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}
}  // namespace

// The replacements keep the standard's signatures, not the parameter names of a library's.
// NOLINTBEGIN(readability-inconsistent-declaration-parameter-name)
void* operator new(std::size_t n) {
    ++allocations;
    if (void* p = std::malloc((n != 0u) ? n : 1)) {
        return p;
    }
    std::abort();
}

void* operator new[](std::size_t n) {
    return operator new(n);
}

void* operator new(std::size_t n, std::align_val_t a) {
    ++allocations;
    if (void* p = allocate_aligned(n, static_cast<std::size_t>(a))) {
        return p;
    }
    std::abort();
}

void* operator new[](std::size_t n, std::align_val_t a) {
    return operator new(n, a);
}

void* operator new(std::size_t n, std::nothrow_t const& /*unused*/) noexcept {
    ++allocations;
    return std::malloc((n != 0u) ? n : 1);
}

void* operator new[](std::size_t n, std::nothrow_t const& /*unused*/) noexcept {
    ++allocations;
    return std::malloc((n != 0u) ? n : 1);
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete[](void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t /*unused*/) noexcept {
    std::free(p);
}

void operator delete[](void* p, std::size_t /*unused*/) noexcept {
    std::free(p);
}

void operator delete(void* p, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

void operator delete[](void* p, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

void operator delete(void* p, std::size_t /*unused*/, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

void operator delete[](void* p, std::size_t /*unused*/, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

// NOLINTEND(readability-inconsistent-declaration-parameter-name)

namespace {

using namespace test;

// The calls of the global operator new and the blocks of the default resource that f makes. A
// block can be seen twice, by the resource and by the operator new under it; counts are only
// compared with zero.
template <class F>
std::size_t counted(F&& f) {
    block_counter resource;
    auto* const previous = std::pmr::set_default_resource(&resource);
    auto const before = allocations;
    f();
    auto const news = allocations - before;
    std::pmr::set_default_resource(previous);
    return news + resource.blocks();
}

struct quiet_handler {
    std::size_t events{};

    bool on_event(mp::event const& /*unused*/, error_code& /*unused*/) {
        ++events;
        return true;
    }
};

void readers() {
    // Sixteen levels of nesting, strings, an extension and a timestamp.
    auto const input = join(repeat(15, 0x91), hex("93 a3 61 62 63 d6 ff 00 00 00 01 c4 01 00"));
    BOOST_TEST_EQ(counted([&] {
                      mp::cursor c(input);
                      error_code ec;
                      std::size_t n = 0;
                      while (!c.done()) {
                          ++n;
                          c.next(ec);
                      }
                      BOOST_TEST(!ec);
                      BOOST_TEST_EQ(n, 35u);
                  }),
                  0u);
    BOOST_TEST_EQ(counted([&] {
                      mp::basic_parser<quiet_handler> p(mp::parse_options{});
                      error_code ec;
                      for (std::size_t i = 0; i < input.size(); ++i) {
                          p.write_some(i + 1 < input.size(), mp::byte_view(input).subspan(i, 1),
                                       ec);
                      }
                      BOOST_TEST(!ec && p.done());
                  }),
                  0u);
    std::array<mp::views::index_record, 32> records{};
    BOOST_TEST_EQ(counted([&] {
                      auto const doc = mp::views::parse_view(input, records);
                      BOOST_TEST(doc.has_value());
                  }),
                  0u);
    std::array<std::byte, 4096> arena{};
    BOOST_TEST_EQ(counted([&] {
                      std::pmr::monotonic_buffer_resource memory(arena.data(), arena.size(),
                                                                 std::pmr::null_memory_resource());
                      auto const doc = mp::views::parse_view(input, &memory);
                      BOOST_TEST(doc.has_value());
                  }),
                  0u);
    // Hostile claims are refused before anything is reserved. The cursor is stepped here, not
    // through by_cursor, whose trace holds standard containers: a debug MSVC STL allocates
    // bookkeeping for each through the global operator new.
    auto const hostile = hex("dd ff ff ff ff c0");
    BOOST_TEST_EQ(counted([&] {
                      mp::cursor c(hostile, unlimited());
                      error_code ec = c.error();
                      while (!c.done()) {
                          c.next(ec);
                      }
                      BOOST_TEST(ec == mp::errc::incomplete);
                      BOOST_TEST(!mp::views::parse_view(hostile, unlimited()));
                  }),
                  0u);
    // Deeper nesting grows frames on the heap, within the depth budget, unless the
    // caller lends them.
    auto const deep = join(repeat(40, 0x91), hex("c0"));
    BOOST_TEST(counted([&] { BOOST_TEST(!by_cursor(deep).ec); }) > 0);
    std::array<mp::parser_frame, 40> frames{};
    BOOST_TEST_EQ(counted([&] {
                      mp::cursor c(deep, mp::parser_workspace{frames});
                      error_code ec;
                      while (!c.done())
                          c.next(ec);
                      BOOST_TEST(!ec);
                  }),
                  0u);
}

void refused_frame() {
    for (bool const limit : {false, true}) {
        std::array<std::byte, 17> storage{};
        mp::span_sink sink{std::span(storage).first(limit ? 17u : 16u)};
        mp::encode_options options;
        options.max_output_bytes = limit ? 16u : 17u;
        mp::encoder writer(sink, options);
        for (unsigned depth = 0; depth != 16; ++depth) {
            BOOST_TEST(writer.begin_array(1).has_value());
        }
        error_code ec;
        auto const calls = counted([&] { ec = writer.begin_array(1).error(); });
        BOOST_TEST_EQ(calls, 0u);
        if (limit) {
            BOOST_TEST(ec == mp::errc::output_limit_exceeded);
        } else {
            BOOST_TEST(ec == webcpp::wire::errc::insufficient_buffer);
        }
        BOOST_TEST_EQ(sink.position(), 16u);
        BOOST_TEST_EQ(writer.bytes_written(), 16u);
    }
}

void writers() {
    std::array<std::byte, 256> storage{};
    BOOST_TEST_EQ(counted([&] {
                      mp::span_sink sink(storage);
                      mp::encoder e(sink);
                      (void)e.begin_map(2);
                      (void)e.str("name");
                      (void)e.str("demo");
                      (void)e.str("length");
                      (void)e.integer(42);
                      (void)e.end_map();
                      BOOST_TEST(e.done());
                      BOOST_TEST_EQ(sink.position(), 19u);
                  }),
                  0u);
    std::array<std::byte, 64> keys{};
    BOOST_TEST_EQ(counted([&] {
                      mp::span_sink sink(storage);
                      mp::encode_options det;
                      det.profile = mp::encoding_profile::deterministic;
                      mp::encoder e(sink, det, mp::encoder_workspace{keys});
                      (void)e.begin_map(2);
                      (void)e.str("a");
                      (void)e.nil();
                      (void)e.str("b");
                      (void)e.nil();
                      (void)e.end_map();
                      BOOST_TEST(e.done());
                  }),
                  0u);
}

}  // namespace

int main() {
    readers();
    refused_frame();
    writers();
    return boost::report_errors();
}
