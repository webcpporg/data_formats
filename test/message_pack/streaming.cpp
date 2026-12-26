// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The push parser over fragmented input: every two-way split and every
// truncation of each fixture, one-byte and empty writes, the suffix after a
// complete root, reset, sticky failures, explicit fail, handler refusals,
// the named callbacks and caller nesting storage.

#include "support/common.hpp"

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace test;

std::vector<bytes> fixtures() {
    std::vector<bytes> out;
    for (const auto* text : {
             "81 a1 61 2a",
             "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a",
             "93 01 02 03",
             "81 a1 61 92 01 81 a1 62 c0",
             "82 a7 63 6f 6d 70 61 63 74 c3 a6 73 63 68 65 6d 61 00",
             "90",
             "80",
             "a0",
             "c4 00",
             "c0",
             "c3",
             "94 cc ff cd ff ff ce ff ff ff ff cf ff ff ff ff ff ff ff ff",
             "94 d0 80 d1 80 00 d2 80 00 00 00 d3 80 00 00 00 00 00 00 00",
             "cf ff ff ff ff ff ff ff ff",
             "d3 80 00 00 00 00 00 00 00",
             "d0 05",
             "ca 7f 80 00 01",
             "cb 7f f0 00 00 00 00 00 01",
             "db 00 00 00 05 68 65 6c 6c 6f",
             "c5 00 03 00 ff 00",
             "c7 03 01 aa bb cc",
             "d8 7f 00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f",
             "d7 ff a1 dc d7 c8 5a 4a f6 a5",
             "c7 0c ff 1d cd 65 00 ff ff ff ff ff ff ff ff",
             "82 91 c0 81 01 02 c4 02 aa bb 93 90 80 a0",
             "dc 00 02 de 00 01 c3 c2 da 00 02 c2 80",
         }) {
        out.push_back(hex(text));
    }
    return out;
}

void every_split() {
    for (auto const& input : fixtures()) {
        auto const reference = by_cursor(input);
        BOOST_TEST(!reference.ec);
        for (std::size_t k = 0; k <= input.size(); ++k) {
            mp::basic_parser<recording_handler> p(mp::parse_options{});
            error_code ec;
            auto const first = mp::byte_view(input).first(k);
            BOOST_TEST_EQ(p.write_some(true, first, ec), k);
            BOOST_TEST(!ec);
            BOOST_TEST_EQ(p.done(), k == input.size());
            auto const rest = mp::byte_view(input).subspan(k);
            auto const n = p.write_some(false, rest, ec);
            BOOST_TEST(!ec);
            BOOST_TEST(p.done());
            BOOST_TEST_EQ(k + n, input.size());
            // Concatenated fragments equal the logical payloads.
            BOOST_TEST(p.handler().out.events == reference.events);
        }
    }
}

void every_truncation() {
    for (auto const& input : fixtures()) {
        for (std::size_t k = 0; k < input.size(); ++k) {
            auto const prefix = mp::byte_view(input).first(k);
            // A final prefix fails exactly as the cursor reports it.
            auto const final = by_parser(prefix);
            auto const cursor = by_cursor(prefix);
            BOOST_TEST(final.ec == mp::errc::incomplete);
            BOOST_TEST(agree(final, cursor));
            // A prefix that is not final waits for more without error.
            mp::basic_parser<recording_handler> p(mp::parse_options{});
            error_code ec;
            BOOST_TEST_EQ(p.write_some(true, prefix, ec), k);
            BOOST_TEST(!ec);
            BOOST_TEST(!p.done());
            p.write_some(false, {}, ec);
            BOOST_TEST(ec == mp::errc::incomplete);
            BOOST_TEST_EQ(p.error_offset() <= k, true);
        }
    }
}

void one_byte_and_empty_writes() {
    for (auto const& input : fixtures()) {
        auto const reference = by_cursor(input);
        mp::basic_parser<recording_handler> p(mp::parse_options{});
        error_code ec;
        BOOST_TEST_EQ(p.write_some(true, {}, ec), 0u);
        BOOST_TEST(!ec);
        for (std::size_t i = 0; i < input.size(); ++i) {
            BOOST_TEST_EQ(p.write_some(true, mp::byte_view(input).subspan(i, 1), ec), 1u);
            BOOST_TEST(!ec);
            BOOST_TEST_EQ(p.write_some(true, {}, ec), 0u);
            BOOST_TEST(!ec);
        }
        // The root completes with its last byte, ends of containers included.
        BOOST_TEST(p.done());
        BOOST_TEST(p.handler().out.events == reference.events);
        BOOST_TEST(by_parser(input, 1).events == reference.events);
        BOOST_TEST(by_parser(input, 3).events == reference.events);
    }
}

void suffix_and_reset() {
    auto const input = hex("92 01 a1 61 c0 c0 ff");
    mp::basic_parser<recording_handler> p(mp::parse_options{});
    error_code ec;
    BOOST_TEST_EQ(p.write_some(false, input, ec), 4u);
    BOOST_TEST(!ec);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(p.position(), 4u);
    // A completed root consumes nothing more until reset.
    BOOST_TEST_EQ(p.write_some(false, mp::byte_view(input).subspan(4), ec), 0u);
    BOOST_TEST(!ec);
    p.reset();
    BOOST_TEST(!p.done());
    BOOST_TEST_EQ(p.write_some(true, mp::byte_view(input).subspan(4), ec), 1u);
    BOOST_TEST(p.done());
    p.reset();
    BOOST_TEST_EQ(p.write_some(true, mp::byte_view(input).subspan(6), ec), 1u);
    BOOST_TEST(p.done());
    BOOST_TEST_EQ(joined(p.handler().out.events),
                  "r0@0 fixarr:[2 e1@1 pfix:1 e1@2 fixstr:s'61' r0@4 fixarr:] r0@0 nil:nil "
                  "r0@0 nfix:-1");
}

void sticky_and_fail() {
    auto const input = hex("92 c1 01");
    mp::basic_parser<recording_handler> p(mp::parse_options{});
    error_code ec;
    BOOST_TEST_EQ(p.write_some(true, input, ec), 1u);
    BOOST_TEST(ec == mp::errc::reserved_marker);
    BOOST_TEST_EQ(p.error_offset(), 1u);
    BOOST_TEST(p.last_error() == mp::errc::reserved_marker);
    BOOST_TEST_EQ(p.write_some(true, input, ec), 0u);
    BOOST_TEST(ec == mp::errc::reserved_marker);
    BOOST_TEST_EQ(p.write_some(false, {}, ec), 0u);
    BOOST_TEST(ec == mp::errc::reserved_marker);
    p.reset();
    BOOST_TEST(!p.last_error());
    BOOST_TEST_EQ(p.write_some(false, mp::byte_view(input).subspan(2), ec), 1u);
    BOOST_TEST(!ec && p.done());
    // An explicit failure persists like any other.
    p.reset();
    p.write_some(true, mp::byte_view(input).first(1), ec);
    p.fail(mp::errc::sink_rejected);
    BOOST_TEST_EQ(p.write_some(false, mp::byte_view(input).subspan(2), ec), 0u);
    BOOST_TEST(ec == mp::errc::sink_rejected);
    BOOST_TEST(!p.done());
    p.fail({});
    p.write_some(false, input, ec);
    BOOST_TEST(ec == mp::errc::handler_error);
}

/** Refuses the n-th event, by returning false or by setting a code. */
struct refusing_handler {
    std::size_t n{};
    bool with_code{};
    std::size_t seen{};

    bool on_event(mp::event const& /*unused*/, error_code& ec) {
        if (++seen != n) {
            return true;
        }
        if (with_code) {
            ec = mp::errc::unknown_field;
            return true;
        }
        return false;
    }
};

void handler_failure() {
    auto const input = hex("93 01 02 03");
    for (bool const code : {false, true}) {
        mp::basic_parser<refusing_handler> p(mp::parse_options(),
                                             refusing_handler{.n = 3, .with_code = code});
        error_code ec;
        BOOST_TEST_EQ(p.write_some(false, input, ec), 2u);
        BOOST_TEST(ec == (code ? error_code(mp::errc::unknown_field)
                               : error_code(mp::errc::handler_error)));
        BOOST_TEST_EQ(p.error_offset(), 2u);
        BOOST_TEST_EQ(p.handler().seen, 3u);
        p.write_some(false, input, ec);
        BOOST_TEST_EQ(p.handler().seen, 3u);
    }
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
    struct throwing_handler {
        static bool on_event(mp::event const& e, error_code& /*unused*/) {
            if (e.kind == mp::event_kind::integer) {
                throw std::runtime_error("refused");
            }
            return true;
        }
    };

    mp::basic_parser<throwing_handler> p(mp::parse_options{});
    error_code ec;
    bool thrown = false;
    try {
        p.write_some(false, input, ec);
    } catch (std::runtime_error const&) {
        thrown = true;
    }
    BOOST_TEST(thrown);
    p.write_some(false, input, ec);
    BOOST_TEST(ec == mp::errc::invalid_state);
    p.reset();
    auto const empty_array = hex("90");
    BOOST_TEST_EQ(p.write_some(false, empty_array, ec), 1u);
    BOOST_TEST(!ec && p.done());
#endif
}

/** Rebuilds the document from the named callbacks alone, through the encoder. */
struct rebuilding_handler {
    bytes out{};
    mp::append_sink<bytes> sink{out};
    mp::encoder<mp::append_sink<bytes>> writer{sink};
    std::string text{};
    std::vector<std::string> log{};
    std::size_t sizes{};

    static bool ok(boost::system::result<void> r) { return r.has_value(); }

    bool on_document_begin(error_code& /*unused*/) {
        log.emplace_back("begin");
        return true;
    }

    bool on_document_end(error_code& /*unused*/) {
        log.emplace_back("end");
        return true;
    }

    bool on_nil(error_code& /*unused*/) { return ok(writer.nil()); }

    bool on_bool(bool b, error_code& /*unused*/) { return ok(writer.boolean(b)); }

    bool on_int64(std::int64_t v, error_code& /*unused*/) { return ok(writer.integer(v)); }

    bool on_uint64(std::uint64_t v, error_code& /*unused*/) { return ok(writer.integer(v)); }

    bool on_float32(float v, error_code& /*unused*/) { return ok(writer.float32(v)); }

    bool on_float64(double v, error_code& /*unused*/) { return ok(writer.float64(v)); }

    bool on_str_size(std::uint32_t /*unused*/, error_code& /*unused*/) {
        ++sizes;
        return true;
    }

    bool append(std::string_view part, std::size_t n) {
        text.append(part);
        return text.size() == n;
    }

    bool on_str_part(std::string_view s, std::size_t n, error_code& /*unused*/) {
        return append(s, n);
    }

    bool on_str(std::string_view s, std::size_t n, error_code& /*unused*/) {
        bool const whole = append(s, n);
        auto const r = writer.str(text);
        text.clear();
        return whole && ok(r);
    }

    bool on_bin_part(mp::byte_view b, std::size_t n, error_code& /*unused*/) {
        return append(mp::as_text(b), n);
    }

    bool on_bin(mp::byte_view b, std::size_t n, error_code& /*unused*/) {
        bool const whole = append(mp::as_text(b), n);
        auto const r = writer.bin(mp::as_bytes(text));
        text.clear();
        return whole && ok(r);
    }

    bool on_ext_part(std::int8_t /*unused*/, mp::byte_view b, std::size_t n,
                     error_code& /*unused*/) {
        return append(mp::as_text(b), n);
    }

    bool on_ext(std::int8_t type, mp::byte_view b, std::size_t n, error_code& /*unused*/) {
        bool const whole = append(mp::as_text(b), n);
        auto const r = writer.ext(type, mp::as_bytes(text));
        text.clear();
        return whole && ok(r);
    }

    bool on_array_begin(std::uint32_t n, error_code& /*unused*/) {
        return ok(writer.begin_array(n));
    }

    bool on_array_end(std::uint32_t /*unused*/, error_code& /*unused*/) {
        return ok(writer.end_array());
    }

    bool on_map_begin(std::uint32_t n, error_code& /*unused*/) { return ok(writer.begin_map(n)); }

    bool on_map_end(std::uint32_t /*unused*/, error_code& /*unused*/) {
        return ok(writer.end_map());
    }
};

void named_callbacks() {
    // Minimal fixtures are rebuilt byte for byte at every split point.
    for (const auto* text : {
             "81 a1 61 2a",
             "82 a4 6e 61 6d 65 a4 64 65 6d 6f a6 6c 65 6e 67 74 68 2a",
             "82 91 c0 81 01 02 c4 02 aa bb 93 90 80 a0",
             "92 c4 06 01 02 03 04 05 06 c7 06 07 11 12 13 14 15 16",
             "94 cf ff ff ff ff ff ff ff ff d3 80 00 00 00 00 00 00 00 ca 7f 80 00 01 "
             "cb 7f f0 00 00 00 00 00 01",
             "92 d9 20 "
             "6161616161616161616161616161616161616161616161616161616161616161"
             " d7 ff a1 dc d7 c8 5a 4a f6 a5",
         }) {
        auto const input = hex(text);
        for (std::size_t k = 0; k <= input.size(); ++k) {
            mp::basic_parser<rebuilding_handler> p(mp::parse_options{});
            error_code ec;
            auto const n = p.write_some(true, mp::byte_view(input).first(k), ec);
            p.write_some(false, mp::byte_view(input).subspan(n), ec);
            BOOST_TEST(!ec);
            BOOST_TEST(p.done());
            BOOST_TEST(p.handler().writer.done());
            BOOST_TEST_EQ(hex_of(p.handler().out), hex_of(input));
            BOOST_TEST_EQ(joined(p.handler().log), "begin end");
        }
    }
    // Each str gets one size callback. Bin and ext counts accumulate across byte writes.
    auto const input = hex("94 a3 61 62 63 a0 c4 03 01 02 03 c7 03 07 11 12 13");
    mp::basic_parser<rebuilding_handler> p(mp::parse_options{});
    error_code ec;
    for (std::size_t i = 0; i < input.size(); ++i) {
        p.write_some(i + 1 < input.size(), mp::byte_view(input).subspan(i, 1), ec);
    }
    BOOST_TEST(!ec && p.done());
    BOOST_TEST_EQ(p.handler().sizes, 2u);
    BOOST_TEST_EQ(hex_of(p.handler().out), hex_of(input));
}

void fragments() {
    // A payload split across writes arrives in fragments with running offsets.
    struct fragment_log {
        std::vector<std::string> parts{};

        bool on_event(mp::event const& e, error_code& /*unused*/) {
            if (e.kind == mp::event_kind::bin) {
                parts.push_back(std::to_string(e.fragment_offset) + ":" + hex_of(e.data) +
                                (e.partial ? "+" : ""));
            }
            return true;
        }
    };

    auto const input = hex("c4 05 01 02 03 04 05");
    mp::basic_parser<fragment_log> p(mp::parse_options{});
    error_code ec;
    p.write_some(true, mp::byte_view(input).first(1), ec);
    p.write_some(true, mp::byte_view(input).subspan(1, 2), ec);
    p.write_some(true, mp::byte_view(input).subspan(3, 2), ec);
    p.write_some(false, mp::byte_view(input).subspan(5), ec);
    BOOST_TEST(!ec && p.done());
    BOOST_TEST_EQ(joined(p.handler().parts), "0:01+ 1:0203+ 3:0405");
}

void workspace() {
    std::array<mp::parser_frame, 2> frames{};
    mp::basic_parser<recording_handler> p(mp::parser_workspace{frames}, mp::parse_options{});
    error_code ec;
    auto const shallow = hex("91 91 c0");
    p.write_some(false, shallow, ec);
    BOOST_TEST(!ec && p.done());
    p.reset();
    auto const deep = hex("91 91 91 c0");
    p.write_some(false, deep, ec);
    BOOST_TEST(ec == mp::errc::workspace_exhausted);
    BOOST_TEST_EQ(p.error_offset(), 2u);
}

void std_error_code() {
    mp::basic_parser<recording_handler> p(mp::parse_options{});
    std::error_code ec;
    std::string const text("\x91\xc1", 2);
    p.write_some(false, text.data(), text.size(), ec);
    BOOST_TEST(ec);
    p.reset();
    std::string const ok("\x91\xc0", 2);
    BOOST_TEST_EQ(p.write_some(false, ok.data(), ok.size(), ec), 2u);
    BOOST_TEST(!ec);
}

}  // namespace

int main() {
    every_split();
    every_truncation();
    one_byte_and_empty_writes();
    suffix_and_reset();
    sticky_and_fail();
    handler_failure();
    named_callbacks();
    fragments();
    workspace();
    std_error_code();
    return boost::report_errors();
}
