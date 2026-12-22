// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include "bookkeeping.hpp"

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <cstddef>
#include <memory_resource>
#include <span>
#include <utility>
#include <webcpp/data_formats/bencode/views/index.hpp>

namespace {
namespace be = webcpp::data_formats::bencode;
namespace views = be::views;
using resource = std::pmr::memory_resource;

template <class P>
concept can_parse = requires(be::byte_view input, P p) { views::parse_view(input, p); };
template <class P>
concept can_inspect = requires(be::byte_view input, P p) { views::inspect_view(input, p); };

static_assert(can_parse<resource*> && can_inspect<resource*>);
static_assert(can_parse<std::nullptr_t> && can_inspect<std::nullptr_t>);
static_assert(!can_parse<resource const*> && !can_inspect<resource const*>);
static_assert(!can_parse<int*> && !can_inspect<int*>);
static_assert(!can_parse<void*> && !can_inspect<void*>);
static_assert(!can_parse<resource&> && !can_inspect<resource&>);

// Track only allocations through this resource. Destruction order matters.
// A standard container's own block (bookkeeping.hpp) is left out of the
// record counts; every request, that block included, is in all_requests.
struct tracked final : resource {
    std::size_t live{}, allocations{}, all_requests{};

private:
    void* do_allocate(std::size_t n, std::size_t alignment) override {
        auto* p = std::pmr::new_delete_resource()->allocate(n, alignment);
        ++all_requests;
        if (!be::test::is_bookkeeping(n, alignment)) {
            live += n;
            ++allocations;
        }
        return p;
    }

    void do_deallocate(void* p, std::size_t n, std::size_t alignment) override {
        if (!be::test::is_bookkeeping(n, alignment)) {
            BOOST_TEST(n <= live);
            live -= n;
        }
        std::pmr::new_delete_resource()->deallocate(p, n, alignment);
    }

    [[nodiscard]] bool do_is_equal(resource const& other) const noexcept override {
        return this == &other;
    }
};

template <class Result>
void expect_error(Result const& r, be::errc why) {
    BOOST_TEST(!r && r.error().code == why);
}

void lifetime() {
    auto const wire = be::as_bytes("d1:ali1eee");
    tracked memory;
    {
        auto parsed = views::parse_view(wire, &memory);
        if (!BOOST_TEST(parsed.has_value())) {
            return;
        }
        BOOST_TEST(memory.live > 0);
        auto const requests = memory.allocations;
        auto const doc = std::move(*parsed);
        BOOST_TEST(memory.allocations == requests);
        auto const root = doc.root();
        BOOST_TEST(root.encoded_bytes().data() == wire.data());
        BOOST_TEST(doc.token_count() == 4);
    }
    BOOST_TEST(memory.live == 0);
    {
        resource* base = &memory;
        auto const legacy = be::as_bytes("03:abc");
        BOOST_TEST(!views::parse_view(legacy, base));
        BOOST_TEST(memory.live == 0);
        auto inspected = views::inspect_view(legacy, base);
        if (!BOOST_TEST(inspected.has_value())) {
            return;
        }
        BOOST_TEST(memory.live > 0);
        BOOST_TEST(!inspected->root().is_canonical());
        BOOST_TEST(inspected->root().encoded_bytes().data() == legacy.data());
    }
    BOOST_TEST(memory.live == 0);
    BOOST_TEST(!views::parse_view(be::as_bytes("li1e"), &memory));
    BOOST_TEST(!views::inspect_view(be::as_bytes("li1e"), &memory));
    BOOST_TEST(memory.live == 0);
}

void overloads() {
    auto const input = be::as_bytes("d1:ali1eee");
    BOOST_TEST(views::parse_view(input, {}));
    BOOST_TEST(views::inspect_view(input, {}));
    resource* null = nullptr;
    expect_error(views::parse_view(input, nullptr), be::errc::invalid_argument);
    expect_error(views::parse_view(input, null), be::errc::invalid_argument);
    expect_error(views::inspect_view(input, nullptr), be::errc::invalid_argument);
    expect_error(views::inspect_view(input, null), be::errc::invalid_argument);

    std::array<views::index_record, 4> slots{};
    auto const short_slots = std::span(slots).first(3);
    expect_error(views::parse_view(input, short_slots), be::errc::workspace_exhausted);
    expect_error(views::inspect_view(input, short_slots), be::errc::workspace_exhausted);
    BOOST_TEST(views::parse_view(input, slots));
    BOOST_TEST(views::inspect_view(input, slots));

    std::array<be::parser_frame, 2> frames{};
    be::parser_workspace shallow{std::span(frames).first(1)};
    tracked memory;
    expect_error(views::parse_view(input, be::parse_options(), &memory, shallow),
                 be::errc::workspace_exhausted);
    expect_error(views::inspect_view(input, slots, be::parse_options(), shallow),
                 be::errc::workspace_exhausted);
    BOOST_TEST(memory.live == 0);
    be::parser_workspace full{frames};
    BOOST_TEST(views::parse_view(input, slots, {}, full));
    BOOST_TEST(views::inspect_view(input, {}, &memory, full));
    BOOST_TEST(memory.live == 0);
}

void bounded() {
    auto const input = be::as_bytes("d1:ali1eee");
    std::array<std::byte, 2048> storage{};
    std::pmr::monotonic_buffer_resource arena(storage.data(), storage.size(),
                                              std::pmr::null_memory_resource());
    BOOST_TEST(views::parse_view(input, &arena));
    BOOST_TEST(views::inspect_view(input, &arena));
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    arena.release();  // Both temporary documents have already been destroyed.
    std::pmr::monotonic_buffer_resource tiny(storage.data(), 1, std::pmr::null_memory_resource());
    auto const a = views::parse_view(input, &tiny);
    auto const b = views::inspect_view(input, &tiny);
    expect_error(a, be::errc::allocation_failure);
    expect_error(b, be::errc::allocation_failure);
    BOOST_TEST(!a && a.error().where == be::stage::index);
    BOOST_TEST(!b && b.error().where == be::stage::index);
    auto* const refuse = std::pmr::null_memory_resource();
    auto const strict = views::parse_view(input, refuse);
    auto const inspected = views::inspect_view(input, refuse);
    for (auto const* result : {&strict, &inspected}) {
        expect_error(*result, be::errc::allocation_failure);
        if (!*result) {
            BOOST_TEST(result->error().where == be::stage::index);
            BOOST_TEST_EQ(result->error().offset.value, 0U);
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
            // Refusing the proxy probe precedes reading the first byte.
            BOOST_TEST_EQ(result->error().consumed, 0U);
#endif
        }
    }
#endif
}

// Caller-owned slots and frames request nothing of any resource, the
// default one included, and building, moving and reading such a document
// throws nothing. The checked iterators of MSVC's debug library allocate
// whenever a standard container is built, so these paths build none.
void fixed_storage() {
    auto const input = be::as_bytes("d1:ali1eee");
    tracked memory;
    auto* const previous = std::pmr::set_default_resource(&memory);
    std::array<views::index_record, 4> parse_slots{};
    std::array<views::index_record, 4> inspect_slots{};
    std::array<be::parser_frame, 2> frames{};
    be::parser_workspace const work{frames};
    auto parsed = views::parse_view(input, parse_slots, be::parse_options(), work);
    auto inspected = views::inspect_view(input, inspect_slots);
    bool const built = parsed && inspected;
    std::size_t tokens{};
    bool borrowed{};
    if (built) {
        auto const doc = std::move(*parsed);
        auto const root = doc.root();
        tokens = doc.token_count() + inspected->token_count();
        borrowed = root.encoded_bytes().data() == input.data() &&
                   inspected->root().encoded_bytes().data() == input.data();
    }
    std::pmr::set_default_resource(previous);
    BOOST_TEST(built && tokens == 8 && borrowed);
    BOOST_TEST_EQ(memory.all_requests, 0U);
}
}  // namespace

int main() {
    lifetime();
    overloads();
    bounded();
    fixed_storage();
    return boost::report_errors();
}
