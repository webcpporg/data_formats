// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Allocation counts, with the global allocation functions replaced for this
// program (allocation_support/hooks.cpp): the parser, the cursor, its Wire
// adapter, the encoder over caller storage and a view over fixed storage
// allocate nothing for documents up to 16 levels deep; a view over a resource
// allocates only through it.

#include "allocation_support/hooks.hpp"
#include "fixtures.hpp"

#include <webcpp/data_formats/bson.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <new>
#include <string_view>

namespace {

namespace bson = webcpp::data_formats::bson;
using boost::system::error_code;

/** A handler that accepts every callback and keeps nothing. */
struct quiet {
    static bool on_document_begin(std::size_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_document_end(std::size_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_array_begin(std::size_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_array_end(std::size_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_key_part(std::string_view /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_key(std::string_view /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_double(double /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_int32(std::int32_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_int64(std::int64_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_datetime(std::int64_t /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_timestamp(bson::timestamp /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_bool(bool /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_null(error_code& /*unused*/) { return true; }

    static bool on_undefined(error_code& /*unused*/) { return true; }

    static bool on_min_key(error_code& /*unused*/) { return true; }

    static bool on_max_key(error_code& /*unused*/) { return true; }

    static bool on_object_id(bson::object_id const& /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_decimal128(bson::decimal128 const& /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_string_part(std::string_view /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_string(std::string_view /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_javascript_part(std::string_view /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_javascript(std::string_view /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_symbol_part(std::string_view /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_symbol(std::string_view /*unused*/, error_code& /*unused*/) { return true; }

    static bool on_binary_part(bson::byte_view /*unused*/, std::uint8_t /*unused*/,
                               error_code& /*unused*/) {
        return true;
    }

    static bool on_binary(bson::byte_view /*unused*/, std::uint8_t /*unused*/,
                          error_code& /*unused*/) {
        return true;
    }

    static bool on_regex_pattern_part(std::string_view /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_regex_pattern(std::string_view /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_regex_options_part(std::string_view /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_regex_options(std::string_view /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_db_pointer_namespace_part(std::string_view /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_db_pointer_namespace(std::string_view /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_db_pointer_id(bson::object_id const& /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_code_with_scope_begin(std::size_t /*unused*/, error_code& /*unused*/) {
        return true;
    }

    static bool on_code_with_scope_end(error_code& /*unused*/) { return true; }
};

void readers() {
    auto const fixtures = webcpp::test::valid_fixtures();
    for (auto const& input : fixtures) {
        auto const before = allocation_hooks::count();
        {
            bson::basic_parser<quiet> p({});
            error_code ec;
            for (std::size_t i = 0; i < input.size(); ++i) {
                p.write_some(true, bson::byte_view(input).subspan(i, 1), ec);
            }
            BOOST_TEST(p.done());
            bson::cursor c(input, ec);
            while (!c.done()) {
                c.next(ec);
            }
            BOOST_TEST(!ec);
            bson::wire_cursor w(input, ec);
            while (!w.done()) {
                w.next(ec);
            }
            BOOST_TEST(!ec);
            std::array<bson::views::index_record, 32> records;
            auto const doc = bson::parse_view(input, records, bson::parse_options(),
                                              std::pmr::null_memory_resource());
            BOOST_TEST(doc.has_value());
        }
        BOOST_TEST_EQ(allocation_hooks::count(), before);
    }
}

/** Count what goes through one resource, whose storage comes from the
    replaced global operator new, so that the hooks see each of its blocks on
    every standard library: std::pmr::new_delete_resource() does not reach
    them where it lives in a runtime DLL (MSVC's /MDd), which has its own
    operator new. */
struct counting final : std::pmr::memory_resource {
    std::size_t count{};

private:
    void* do_allocate(std::size_t n, std::size_t a) override {
        ++count;
        return ::operator new(n, std::align_val_t{a});
    }

    // The unsized form: under Clang before 19, which enables sized
    // deallocation only with -fsized-deallocation, the standard library
    // declares no sized form.
    void do_deallocate(void* p, std::size_t /*unused*/, std::size_t a) override {
        ::operator delete(p, std::align_val_t{a});
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& o) const noexcept override {
        return this == &o;
    }
};

void resources() {
    auto const input = webcpp::test::valid_fixtures()[3];
    counting memory;
    auto const before = allocation_hooks::count();
    {
        auto const doc = bson::parse_view(input, &memory);
        BOOST_TEST(doc.has_value());
    }
    // Every global allocation of the build went through the resource.
    BOOST_TEST_EQ(allocation_hooks::count() - before, memory.count);
    BOOST_TEST(memory.count > 0);
}

void encoder() {
    std::array<std::byte, 256> storage{};
    auto const before = allocation_hooks::count();
    {
        bson::span_sink sink(storage);
        bson::encoder<bson::span_sink> e(sink);
        BOOST_TEST(e.begin_document() && e.key("a") && e.begin_array() && e.int32(1) &&
                   e.string("text") && e.regex("p", "imx") && e.end_array() && e.key("w") &&
                   e.begin_code_with_scope("c") && e.begin_document() && e.end_document() &&
                   e.end_code_with_scope() && e.end_document());
        BOOST_TEST(e.done());
    }
    BOOST_TEST_EQ(allocation_hooks::count(), before);
}

}  // namespace

int main() {
    readers();
    resources();
    encoder();
    return boost::report_errors();
}
