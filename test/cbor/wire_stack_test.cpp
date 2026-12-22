// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The stack canary of lazy projection. A WebAssembly program has the stack it
// was linked with, 64 KiB by default, and the Jamfile pins exactly that for
// this test on every wasm target, with Emscripten's overflow check on. A
// projection keeps one traversal frame per nesting level of the destination
// while it projects the children, and runs a structural scan at the deepest
// level, so the library below nests seven container levels (records, a map
// and sequences) and is projected under both unknown-key policies, with
// nested unknown entries skipped at the deepest level, then converted through
// Codecs. See Resources in doc/cbor/wire.adoc for the stack settings.

#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
#include <webcpp/data_formats/cbor/views/item.hpp>

#include <webcpp/data_formats/cbor/adapters/context.hpp>

#include "wire_model.hpp"

#include <boost/core/lightweight_test.hpp>
#include <boost/describe.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace cbor = webcpp::data_formats::cbor;
namespace codecs = webcpp::codecs;
namespace wire = webcpp::wire;
using boost::system::error_code;

namespace {
namespace deep {
struct leaf {
    std::string name{};
    std::uint64_t size{};
    bool operator==(leaf const&) const = default;
};
BOOST_DESCRIBE_STRUCT(leaf, (), (name, size))

struct group {
    std::vector<leaf> files{};
    bool operator==(group const&) const = default;
};
BOOST_DESCRIBE_STRUCT(group, (), (files))

struct shelf {
    std::map<std::string, group> groups{};
    bool operator==(shelf const&) const = default;
};
BOOST_DESCRIBE_STRUCT(shelf, (), (groups))

struct library {
    std::vector<shelf> shelves{};
    bool operator==(library const&) const = default;
};
BOOST_DESCRIBE_STRUCT(library, (), (shelves))

/** A leaf with an unknown nested entry before and after its fields. */
struct padded_leaf {
    std::vector<std::vector<std::uint64_t>> before{};
    std::string name{};
    std::uint64_t size{};
    std::map<std::string, std::vector<std::string>> after{};
};
BOOST_DESCRIBE_STRUCT(padded_leaf, (), (before, name, size, after))

struct padded_group {
    std::vector<padded_leaf> files{};
};
BOOST_DESCRIBE_STRUCT(padded_group, (), (files))

struct padded_shelf {
    std::map<std::string, padded_group> groups{};
};
BOOST_DESCRIBE_STRUCT(padded_shelf, (), (groups))

struct padded_library {
    std::vector<padded_shelf> shelves{};
};
BOOST_DESCRIBE_STRUCT(padded_library, (), (shelves))
}  // namespace deep

deep::library sample_library() {
    deep::group const group{.files = {{.name = "a", .size = 1}, {.name = "b", .size = 2}}};
    return {.shelves = {{.groups = {{"x", group}, {"y", group}}}, {.groups = {{"z", group}}}}};
}

deep::padded_library padded_library() {
    deep::padded_leaf const leaf{
        .before = {{1, 2}, {3}},
        .name = "a",
        .size = 1,
        .after = {{"k", {"v", "w"}}},
    };
    deep::padded_group const group{.files = {leaf, leaf}};
    return {.shelves = {{.groups = {{"x", group}}}}};
}

// The encoders run in their own frames, before any projection starts.
std::vector<std::uint8_t> library_bytes() {
    error_code ec;
    auto bytes = wire_test::encode(sample_library(), cbor::encoding_profile::general, ec);
    BOOST_TEST(!ec);
    return bytes;
}

std::vector<std::uint8_t> padded_bytes() {
    error_code ec;
    auto bytes = wire_test::encode(padded_library(), cbor::encoding_profile::general, ec);
    BOOST_TEST(!ec);
    return bytes;
}

void project_closed() {
    auto const bytes = library_bytes();
    auto document = cbor::views::read(cbor::bytes_view(bytes));
    BOOST_TEST(document.has_value());
    if (!document) {
        return;
    }
    deep::library out;
    error_code ec;
    cbor::adapters::project(document->root(), out, ec);
    BOOST_TEST(!ec);
    BOOST_TEST(out == sample_library());
}

void project_ignoring_nested_entries() {
    auto const bytes = padded_bytes();
    auto document = cbor::views::read(cbor::bytes_view(bytes));
    BOOST_TEST(document.has_value());
    if (!document) {
        return;
    }
    deep::library out;
    error_code ec;
    cbor::adapters::project(document->root(), out, ec, {.unknown = wire::unknown_keys::ignore});
    BOOST_TEST(!ec);
    BOOST_TEST_EQ(out.shelves.size(), 1U);
    if (!out.shelves.empty()) {
        auto const& files = out.shelves[0].groups["x"].files;
        BOOST_TEST_EQ(files.size(), 2U);
        BOOST_TEST(files.size() == 2 && files[1] == (deep::leaf{.name = "a", .size = 1}));
    }
    // The same input is refused by the closed default at the deepest record.
    deep::library closed;
    cbor::adapters::project(document->root(), closed, ec);
    BOOST_TEST(ec == wire::errc::unknown_field);
}

/** A context that opens records to unknown keys. */
struct open_records {
    wire::project_options projection{.unknown = wire::unknown_keys::ignore};
};

void convert_through_codecs() {
    // Typed parsing and the counting and writing passes of the same types.
    auto const encoded = codecs::encode(cbor::format(), sample_library());
    BOOST_TEST(encoded.has_value());
    if (!encoded) {
        return;
    }
    BOOST_TEST(*encoded == library_bytes());
    auto const decoded = codecs::decode<deep::library>(cbor::format(), *encoded);
    BOOST_TEST(decoded.has_value() && *decoded == sample_library());
    auto const open = cbor::adapters::with_context(cbor::format(), open_records{});
    auto const padded = codecs::decode<deep::library>(open, padded_bytes());
    BOOST_TEST(padded.has_value() && padded->shelves.size() == 1U);
}

}  // namespace

int main() {
    project_closed();
    project_ignoring_nested_entries();
    convert_through_codecs();
    return boost::report_errors();
}
