// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/basic_parser.hpp>
#include <webcpp/data_formats/bencode/validate.hpp>

#include <array>
#include <boost/core/lightweight_test.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
namespace be = webcpp::data_formats::bencode;
using code = boost::system::error_code;
using text = std::string_view;
using namespace std::string_view_literals;

// Reconstruct a small canonical input using only the named callbacks.
// The direct parser is structural, so object keys are observed in wire order.
struct recorder {
    static constexpr std::size_t max_array_size = 8;
    static constexpr std::size_t max_dictionary_size = 8;
    static constexpr std::size_t max_key_size = 5;
    static constexpr std::size_t max_bytes_size = 12;
    static constexpr std::size_t max_integer_digits = 64;

    std::string wire, decimal;
    std::size_t starts{}, ends{}, declared{}, received{}, final_keys{}, final_strings{};
    std::size_t pairs{}, elements{};

    bool on_document_begin(code& /*unused*/) {
        ++starts;
        wire.clear();
        decimal.clear();
        return true;
    }

    bool on_document_end(code& /*unused*/) {
        ++ends;
        return true;
    }

    bool on_array_begin(code& /*unused*/) {
        wire += 'l';
        return true;
    }

    bool on_array_end(std::size_t n, code& /*unused*/) {
        elements = n;
        wire += 'e';
        return true;
    }

    bool on_dictionary_begin(code& /*unused*/) {
        wire += 'd';
        return true;
    }

    bool on_dictionary_end(std::size_t n, code& /*unused*/) {
        pairs = n;
        wire += 'e';
        return true;
    }

    bool size(std::size_t n) {
        received = 0;
        declared = n;
        wire += std::to_string(n);
        wire += ':';
        return true;
    }

    bool on_key_size(std::size_t n, code& /*unused*/) { return size(n); }

    bool on_bytes_size(std::size_t n, code& /*unused*/) { return size(n); }

    bool fragment(be::byte_view bytes, std::size_t n, bool final) {
        received += bytes.size();
        BOOST_TEST(n == received && n <= declared);
        BOOST_TEST(final == (n == declared));
        BOOST_TEST(!bytes.empty() || (final && n == 0));
        if (!bytes.empty()) {
            wire.append(be::as_text(bytes));
        }
        return true;
    }

    bool on_key_part(be::byte_view bytes, std::size_t n, code& /*unused*/) {
        return fragment(bytes, n, false);
    }

    bool on_key(be::byte_view bytes, std::size_t n, code& /*unused*/) {
        ++final_keys;
        return fragment(bytes, n, true);
    }

    bool on_bytes_part(be::byte_view bytes, std::size_t n, code& /*unused*/) {
        return fragment(bytes, n, false);
    }

    bool on_bytes(be::byte_view bytes, std::size_t n, code& /*unused*/) {
        ++final_strings;
        return fragment(bytes, n, true);
    }

    bool on_integer_part(text part, std::size_t n, code& /*unused*/) {
        BOOST_TEST(!part.empty());
        decimal.append(part);
        BOOST_TEST(n == decimal.size());
        return true;
    }

    bool complete(text last, std::size_t n, text expected) {
        decimal.append(last);
        BOOST_TEST(n == decimal.size());
        BOOST_TEST(decimal == expected);
        wire += 'i';
        wire += decimal;
        wire += 'e';
        decimal.clear();
        return true;
    }

    bool on_int64(std::int64_t x, text last, std::size_t n, code& /*unused*/) {
        return complete(last, n, std::to_string(x));
    }

    bool on_uint64(std::uint64_t x, text last, std::size_t n, code& /*unused*/) {
        return complete(last, n, std::to_string(x));
    }

    bool on_big_integer(text last, std::size_t n, code& /*unused*/) {
        return complete(last, n, "18446744073709551616");
    }
};

using parser = be::basic_parser<recorder>;

void partitions(text input) {
    parser p({});
    code ec;
    // Each bit chooses whether to cut between two successive octets.
    auto const count = std::size_t{1} << (input.size() - 1);
    for (std::size_t mask = 0; mask < count; ++mask) {
        p.reset();
        std::size_t first = 0;
        for (std::size_t end = 1; end <= input.size(); ++end) {
            auto const more = end != input.size();
            if (more && ((mask & (std::size_t{1} << (end - 1))) == 0)) {
                continue;
            }
            auto piece = std::string(input.substr(first, end - first));
            auto const used = p.write_some(more, piece.data(), piece.size(), ec);
            piece.assign(piece.size(), '!');
            if (!BOOST_TEST(!ec && used == piece.size() && p.done() == !more)) {
                return;
            }
            BOOST_TEST(p.write_some(true, nullptr, 0, ec) == 0 && !ec);
            first = end;
        }
        auto const& h = std::as_const(p).handler();
        BOOST_TEST(h.wire == input && h.starts == mask + 1 && h.ends == h.starts);
        if (input == "d0:0:e") {
            BOOST_TEST(h.final_keys == h.starts && h.final_strings == h.starts);
        }
    }
    for (std::size_t cut = 0; cut < input.size(); ++cut) {
        p.reset();
        auto const head = input.substr(0, cut);
        BOOST_TEST(p.write_some(true, head.data(), head.size(), ec) == cut && !ec);
        BOOST_TEST(p.write_some(true, nullptr, 0, ec) == 0 && !ec && !p.done());
        BOOST_TEST(p.write_some(false, nullptr, 0, ec) == 0 && !p.done());
        BOOST_TEST(ec == be::errc::incomplete_document || ec == be::errc::incomplete_string);
        BOOST_TEST(p.write_some(false, input.data(), input.size(), ec) == 0 &&
                   ec == p.last_error());
    }
}

void framing() {
    parser p({});
    code ec;
    BOOST_TEST(p.write_some(true, "5:", 2, ec) == 2 && !ec);
    BOOST_TEST(p.write_some(true, "he", 2, ec) == 2 && !ec);
    BOOST_TEST(p.write_some(true, nullptr, 0, ec) == 0 && !ec);
    BOOST_TEST(p.write_some(true, "l", 1, ec) == 1 && !ec);
    BOOST_TEST(p.write_some(false, "loXYZ", 5, ec) == 2 && !ec && p.done());
    BOOST_TEST(p.handler().wire == "5:hello");
    BOOST_TEST(p.write_some(false, "XYZ", 3, ec) == 0 && !ec);
    p.reset();
    BOOST_TEST(p.write_some(true, "3:a", 3, ec) == 3 && !ec);
    BOOST_TEST(p.write_some(false, nullptr, 0, ec) == 0 && ec == be::errc::incomplete_string);
    p.fail(be::errc::sink_error);
    BOOST_TEST(p.write_some(false, "le", 2, ec) == 0 && ec == be::errc::sink_error);
    p.fail({});
    BOOST_TEST(p.last_error() == be::errc::handler_error);
    p.reset();
    std::error_code std_ec;
    BOOST_TEST(p.write_some(true, "i-98", 4, std_ec) == 4 && !std_ec && !p.done());
    p.reset();
    BOOST_TEST(p.write_some(false, "i7e", 3, std_ec) == 3 && !std_ec && p.done());
    BOOST_TEST(p.handler().wire == "i7e");

    auto const wire = be::as_bytes("leX");
    auto const strict = be::validate_canonical(wire);
    BOOST_TEST(!strict && strict.error().code == be::errc::trailing_data &&
               strict.error().consumed == 2 && strict.error().offset.value == 2);
    auto accept = [](be::event const&) -> be::result<be::flow> { return be::flow::next; };
    auto prefix = be::read_all(accept, wire, {.limits = be::limits(), .mode = be::framing::prefix});
    BOOST_TEST(prefix && prefix->consumed == 2);
}

void keys() {
    for (auto const input : {
             "d0:0:0:0:e"sv,
             "d1:b0:1:a0:e"sv,
             "d1:\xff"
             "0:1:\x80"
             "0:e"sv,
         }) {
        auto const expected = input[1] == '0' ? be::errc::duplicate_dictionary_key
                                              : be::errc::unordered_dictionary_keys;
        auto const strict = be::validate_canonical(be::as_bytes(input));
        BOOST_TEST(!strict && strict.error().code == expected);
        parser p({});
        code ec;
        for (char const c : input) {
            BOOST_TEST(p.write_some(true, &c, 1, ec) == 1 && !ec);
        }
        BOOST_TEST(p.done() && p.handler().wire == input && p.handler().pairs == 2);
    }
    BOOST_TEST(
        be::validate_canonical(be::as_bytes("d1:\x7f"
                                            "0:1:\x80"
                                            "0:e")));
    BOOST_TEST(be::validate_canonical(be::as_bytes("d1:ad0:0:e1:b0:e")));
    auto const duplicate = be::validate_canonical(be::as_bytes("d1:ad0:0:e1:a0:e"));
    BOOST_TEST(!duplicate && duplicate.error().code == be::errc::duplicate_dictionary_key);
}

void rejected(text input, std::size_t consumed, be::errc why, be::limits limits = {}) {
    parser p(be::parse_options{.limits = limits});
    for (std::size_t cut = 0; cut <= input.size(); ++cut) {
        p.reset();
        code ec;
        auto const head = input.substr(0, cut);
        auto const tail = input.substr(cut);
        auto used = p.write_some(true, head.data(), head.size(), ec);
        if (!ec) {
            used += p.write_some(false, tail.data(), tail.size(), ec);
        }
        BOOST_TEST(!p.done() && ec == why && used == consumed);
        BOOST_TEST(p.write_some(false, "le", 2, ec) == 0 && ec == why);
    }
}

void limits_and_syntax() {
    using enum be::errc;
    rejected("i-0e", 2, invalid_integer);
    rejected("i01e", 2, invalid_integer);
    rejected("i-e", 2, invalid_integer);
    rejected("i+1e", 1, invalid_integer);
    rejected("d1:ae", 4, invalid_dictionary_key);
    rejected("di0ee", 1, invalid_dictionary_key);
    rejected("1x", 1, invalid_string_length);
    rejected("01:x", 1, non_canonical_encoding);
    rejected("d6:abcdef0:e", 3, size_limit_exceeded);
    rejected("13:abcdefghijklm", 1, size_limit_exceeded);
    rejected("lleee", 1, depth_limit_exceeded, {.max_depth = 1});
    rejected("10:abcdefghij", 1, digit_limit_exceeded, {.max_length_digits = 1});
    // Exhaust the span mid-header, mid-payload and just before the next item.
    for (auto const budget : {2U, 6U, 14U}) {
        rejected("l10:abcdefghiji0ee", budget, size_limit_exceeded, {.max_document_size = budget});
    }
    rejected("i-12e", 3, digit_limit_exceeded, {.max_integer_digits = 1});
    rejected("d1:k0:e", 4, token_limit_exceeded, {.max_tokens = 2});
    rejected("l0:0:e", 3, element_limit_exceeded, {.max_array_elements = 1});
    rejected("d0:0:e", 1, element_limit_exceeded, {.max_dictionary_entries = 0});
    parser p(be::parse_options{.limits = {.max_document_size = 3}});
    code ec;
    BOOST_TEST(p.write_some(false, "i12e", 4, ec) == 3 && ec == size_limit_exceeded);
    // The terminator is outside this budget. The digits are still a partial callback.
    BOOST_TEST(p.handler().decimal == "12");
    p.reset();
    BOOST_TEST(p.write_some(false, "i1eX", 4, ec) == 3 && !ec && p.done());
}

// Hiding the recorder's size callbacks is the point: the parser must work without them.
struct no_size_callbacks : recorder {
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method)
    bool on_key_size(std::size_t, code&) = delete;
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method)
    bool on_bytes_size(std::size_t, code&) = delete;
};

void inspection() {
    be::parse_options opts;
    opts.policy = be::parsing_mode::inspect;
    be::basic_parser<no_size_callbacks> p(opts);
    code ec;
    BOOST_TEST(p.write_some(false, "d00:00:e", 8, ec) == 8 && !ec && p.done());
    BOOST_TEST(p.handler().final_keys == 1 && p.handler().final_strings == 1);

    unsigned flagged = 0;
    auto inspect = [&](be::event const& e) -> be::result<be::flow> {
        if (e.nonminimal &&
            (e.type == be::event_kind::key || e.type == be::event_kind::bytes_begin)) {
            ++flagged;
        }
        return be::flow::next;
    };
    BOOST_TEST(be::read_all(inspect, be::as_bytes("d00:00:e"), opts));
    BOOST_TEST(flagged == 2);

    auto const spelling = std::to_string(std::numeric_limits<std::size_t>::max()) + "0:";
    be::limits bounds;
    bounds.max_string_size = std::numeric_limits<std::size_t>::max();
    bounds.max_length_digits = spelling.size();
    auto const r = be::validate_canonical(be::as_bytes(spelling), bounds);
    BOOST_TEST(!r && r.error().code == be::errc::integer_overflow &&
               r.error().consumed == spelling.size() - 2);
}

void workspace() {
    std::array<be::parser_frame, 1> frames{};
    parser p(be::parser_workspace{frames}, {});
    code ec;
    BOOST_TEST(p.write_some(false, "llee", 4, ec) == 1 && ec == be::errc::workspace_exhausted);
    p.reset();
    BOOST_TEST(p.write_some(false, "li1ee", 5, ec) == 5 && !ec && p.done());
    BOOST_TEST(p.handler().elements == 1);
    p.reset();
    BOOST_TEST(p.write_some(false, "llee", 4, ec) == 1 && ec == be::errc::workspace_exhausted);
}

struct stop_on_size : recorder {
    static bool on_key_size(std::size_t /*unused*/, code& ec) {
        ec = be::errc::sink_error;
        return false;
    }
};

struct stop_on_part : recorder {
    static bool on_bytes_part(be::byte_view /*unused*/, std::size_t /*unused*/, code& /*unused*/) {
        return false;
    }
};

struct stop_on_string : recorder {
    static bool on_bytes(be::byte_view /*unused*/, std::size_t /*unused*/, code& ec) {
        ec = be::errc::sink_error;
        return false;
    }
};

struct stop_at_end : recorder {
    static bool on_document_end(code& ec) {
        ec = be::errc::sink_error;
        return true;
    }
};

void interruptions() {
    code ec;
    be::basic_parser<stop_on_size> key({});
    BOOST_TEST(key.write_some(false, "d1:k0:e", 7, ec) == 3 && ec == be::errc::sink_error);
    BOOST_TEST(key.handler().final_keys == 0);
    be::basic_parser<stop_on_part> bytes({});
    BOOST_TEST(bytes.write_some(true, "5:", 2, ec) == 2 && !ec);
    BOOST_TEST(bytes.write_some(true, "ab", 2, ec) == 2 && ec == be::errc::handler_error);
    BOOST_TEST(bytes.write_some(false, "cde", 3, ec) == 0 && ec == be::errc::handler_error);
    // A rejection at the end of a complete payload must leave the next item untouched.
    be::basic_parser<stop_on_string> item({});
    BOOST_TEST(item.write_some(false, "l2:xyi3ee", 9, ec) == 5 && ec == be::errc::sink_error);
    BOOST_TEST(item.handler().wire == "l2:" && !item.done());
    BOOST_TEST(item.write_some(false, "i3ee", 4, ec) == 0 && ec == be::errc::sink_error);
    be::basic_parser<stop_at_end> end({});
    BOOST_TEST(end.write_some(false, "leX", 3, ec) == 2 && ec == be::errc::sink_error &&
               !end.done());

    auto stop = [](be::event const&) -> be::result<be::flow> { return be::flow::stop; };
    auto const r = be::read_all(stop, be::as_bytes("le"));
    BOOST_TEST(!r && r.error().code == be::errc::handler_error && r.error().consumed == 0);
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    auto exhausted = [](be::event const&) -> be::result<be::flow> { throw std::bad_alloc{}; };
    auto const thrown = be::read_all(exhausted, be::as_bytes("le"));
    BOOST_TEST(!thrown && thrown.error().code == be::errc::allocation_failure);
#endif
}
}  // namespace

int main() {
    for (auto const input : {
             "0:"sv,
             "i-12e"sv,
             "d0:0:e"sv,
             "ld1:klee0:e"sv,
             "d2:ab2:\0\xff"
             "e"sv,
             "li0ei-1ee"sv,
             "li7e0:2:xye"sv,
             "10:0123456789"sv,
         }) {
        partitions(input);
    }
    framing();
    keys();
    limits_and_syntax();
    inspection();
    workspace();
    interruptions();
    return boost::report_errors();
}
