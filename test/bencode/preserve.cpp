// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <string>
#include <string_view>
#include <webcpp/data_formats/bencode/encoder.hpp>
#include <webcpp/data_formats/bencode/sink.hpp>
#include <webcpp/data_formats/bencode/views.hpp>

namespace {
namespace be = webcpp::data_formats::bencode;
using namespace std::string_view_literals;
using segments = std::array<be::byte_view, 3>;

// Keep input and scratch alive and unchanged until all three segments are sent.
// Scratch must be disjoint from both inputs. No insertion or key reordering.
be::result<segments> replace_announce(be::byte_view input, be::byte_view replacement,
                                      be::buffer scratch) {
    auto field = be::views::find_view(input, "announce");
    if (!field) {
        return field.error();
    }
    auto const interval = field->source_range();
    auto const marker = field->encoded_bytes().front();
    if (marker < std::byte{'0'} || marker > std::byte{'9'}) {
        return be::fail(be::errc::type_mismatch, interval.begin.value);
    }

    be::span_sink sink(scratch);
    be::encoder writer(sink);
    if (auto const r = writer.bytes(replacement); !r) {
        return r.error();
    }
    if (auto const r = writer.finish(); !r) {
        return r.error();
    }
    return segments{
        input.first(interval.begin.value),
        scratch.first(sink.bytes_written()),
        input.subspan(interval.end.value),
    };
}
}  // namespace

int main() {
    constexpr auto original = "d8:announce3:old4:infod1:ali1e1:xee1:x4:\0\xff:ee"sv;
    auto const input = be::as_bytes(original);
    std::array<std::byte, 64> scratch{};
    auto const url = be::as_bytes("https://x");
    auto changed = replace_announce(input, url, scratch);
    if (!BOOST_TEST(changed.has_value())) {
        return boost::report_errors();
    }
    auto [prefix, encoded, suffix] = *changed;
    BOOST_TEST(prefix.data() == input.data());
    BOOST_TEST(encoded.data() == scratch.data());
    BOOST_TEST(be::as_text(encoded) == "9:https://x");
    BOOST_TEST(suffix.data() == input.data() + original.find("4:info"));

    // Reassemble only for verification. A consumer can send the segments directly.
    std::string joined;
    for (auto const part : *changed) {
        joined.append(be::as_text(part));
    }
    for (auto const* key : {"info", "x"}) {
        auto before = be::views::find_view(input, key);
        auto after = be::views::find_view(be::as_bytes(joined), key);
        if (!BOOST_TEST(before && after)) {
            continue;
        }
        auto const offset = before->source_range().begin.value - (suffix.data() - input.data());
        BOOST_TEST(suffix.data() + offset == before->encoded_bytes().data());
        BOOST_TEST(be::as_text(before->encoded_bytes()) == be::as_text(after->encoded_bytes()));
    }
    auto const absent = replace_announce(be::as_bytes("de"), url, scratch);
    BOOST_TEST(!absent && absent.error().code == be::errc::key_not_found);
    auto const wrong = replace_announce(be::as_bytes("d8:announcei1ee"), url, scratch);
    BOOST_TEST(!wrong && wrong.error().code == be::errc::type_mismatch);
    BOOST_TEST(!replace_announce(input.first(input.size() - 1), url, scratch));
    BOOST_TEST(!replace_announce(input, url, be::buffer(scratch).first(2)));
    return boost::report_errors();
}
