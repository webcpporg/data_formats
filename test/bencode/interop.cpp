// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <string>
#include <string_view>

namespace bc = webcpp::data_formats::bencode;
using namespace std::string_view_literals;

namespace {

// Validate independent protocol fixtures with the strict reader and index.
void check_document(std::string_view wire) {
    auto const bytes = bc::as_bytes(wire);
    BOOST_TEST(bc::validate_canonical(bytes).has_value());
    auto index = bc::views::parse_view(bytes);
    if (BOOST_TEST(index.has_value())) {
        auto const root = index->root();
        BOOST_TEST(root.encoded_bytes().data() == bytes.data());
        BOOST_TEST(bc::as_text(root.encoded_bytes()) == wire);
    }
}

void metadata_suffix() {
    // BEP 9, data. The final four bytes of piece 1 belong to the metadata.
    constexpr auto header = "d8:msg_typei1e5:piecei1e10:total_sizei16388ee"sv;
    constexpr auto block =
        "\x00\xff"
        "ee"sv;
    static_assert(header.size() == 45);
    std::string message{header};
    message.append(block);
    auto const input = bc::as_bytes(message);
    auto const whole = bc::validate_canonical(input);
    BOOST_TEST(!whole && whole.error().code == bc::errc::trailing_data &&
               whole.error().offset.value == header.size());
    auto observe = [](bc::event const&) -> bc::result<bc::flow> { return bc::flow::next; };
    bc::parse_options options;
    options.mode = bc::framing::prefix;
    auto prefix = bc::read_all(observe, input, options);
    if (!BOOST_TEST(prefix && prefix->consumed == header.size())) {
        return;
    }
    check_document(bc::as_text(input.first(prefix->consumed)));
    BOOST_TEST(bc::as_text(input.subspan(prefix->consumed)) == block);
}

void ping_response() {
    // BEP 5, ping, published response example.
    constexpr auto reply = "d1:rd2:id20:mnopqrstuvwxyz123456e1:t2:aa1:y1:re"sv;
    check_document(reply);
    auto document = bc::views::parse_view(bc::as_bytes(reply));
    if (!BOOST_TEST(document.has_value())) {
        return;
    }
    auto transaction = document->root().at("t");
    BOOST_TEST(transaction && bc::as_text(transaction->payload_bytes()) == "aa");
    auto response = document->root().at("r");
    if (!BOOST_TEST(response.has_value())) {
        return;
    }
    auto id = response->at("id");
    BOOST_TEST(id && bc::as_text(id->payload_bytes()) == "mnopqrstuvwxyz123456");
}

void immutable_put() {
    // BEP 44, immutable put. Both the token and v may contain arbitrary octets.
    constexpr auto wire =
        "d1:ad2:id20:abcdefghij01234567895:token3:t\0k1:v4:\x00\x80\xff"
        "ee"
        "1:q3:put1:t2:aa1:y1:qe"sv;
    check_document(wire);
    auto const input = bc::as_bytes(wire);
    auto index = bc::views::parse_view(input);
    if (!BOOST_TEST(index.has_value())) {
        return;
    }
    auto args = index->root().at("a");
    if (!BOOST_TEST(args.has_value())) {
        return;
    }
    auto item = args->at("v");
    if (!BOOST_TEST(item.has_value())) {
        return;
    }
    // The immutable target covers six bytes. Only four are payload bytes.
    BOOST_TEST(item->encoded_bytes().data() == input.data() + 47);
    BOOST_TEST(bc::as_text(item->encoded_bytes()) ==
               "4:\x00\x80\xff"
               "e"sv);
    BOOST_TEST(bc::as_text(item->payload_bytes()) ==
               "\x00\x80\xff"
               "e"sv);
}

void hybrid_torrent() {
    // BEP 3, trackers, and BEP 52, infohash and piece layers. File a holds
    // 16,385 zero bytes. The two v1 SHA-1 digests cover 16 KiB and one byte.
    // The v2 root is SHA-256 of the two concatenated SHA-256 leaf digests.
    constexpr auto root =
        "\x47\x7e\x14\xff\x34\x53\xec\x4e\xc3\x85\x5f\x87\x53\xcb\x07\x28"
        "\x8a\xad\xe5\x61\x8a\x47\x3c\xcc\x2a\xb1\x20\x88\x86\xe4\x60\xec"sv;
    constexpr auto pieces =
        "\x89\x72\x56\xb6\x70\x9e\x1a\x4d\xa9\xda\xba\x92\xb6\xbd\xe3\x9c"
        "\xcf\xcc\xd8\xc1\x5b\xa9\x3c\x9d\xb0\xcf\xf9\x3f\x52\xb5\x21\xd7"
        "\x42\x0e\x43\xf6\xed\xa2\x78\x4f"sv;
    constexpr auto layer =
        "\x4f\xe7\xb5\x9a\xf6\xde\x3b\x66\x5b\x67\x78\x8c\xc2\xf9\x98\x92"
        "\xab\x82\x7e\xfa\xe3\xa4\x67\x34\x2b\x3b\xb4\xe3\xbc\x8e\x5b\xfe"
        "\x6e\x34\x0b\x9c\xff\xb3\x7a\x98\x9c\xa5\x44\xe6\xbb\x78\x0a\x2c"
        "\x78\x90\x1d\x3f\xb3\x37\x38\x76\x85\x11\xa3\x06\x17\xaf\xa0\x1d"sv;
    static_assert(root.size() == 32 && pieces.size() == 40 && layer.size() == 64);

    std::string info{"d9:file treed1:ad0:d6:lengthi16385e11:pieces root32:"};
    info.append(root);
    info.append("eee6:lengthi16385e12:meta versioni2e4:name1:a12:piece lengthi16384e6:pieces40:");
    info.append(pieces);
    info.append("e");
    std::string wire{"d8:announce25:https://tracker.invalid/a4:info"};
    wire.append(info);
    wire.append("12:piece layersd32:");
    wire.append(root);
    wire.append("64:");
    wire.append(layer);
    wire.append("ee");
    check_document(wire);

    auto const input = bc::as_bytes(wire);
    auto index = bc::views::parse_view(input);
    if (!BOOST_TEST(index.has_value())) {
        return;
    }
    auto hash_input = index->root().at("info");
    if (!BOOST_TEST(hash_input.has_value())) {
        return;
    }
    BOOST_TEST(hash_input->source_range().begin.value == 45);
    BOOST_TEST(hash_input->source_range().end.value == 248);
    BOOST_TEST(hash_input->encoded_bytes().data() == input.data() + 45);
    BOOST_TEST(bc::as_text(hash_input->encoded_bytes()) == info);
    auto v1 = hash_input->at("pieces");
    BOOST_TEST(v1 && bc::as_text(v1->payload_bytes()) == pieces);

    auto layers = index->root().at("piece layers");
    if (!BOOST_TEST(layers.has_value())) {
        return;
    }
    auto v2 = layers->at(bc::as_bytes(root));
    BOOST_TEST(v2 && v2->payload_bytes().data() == input.data() + 302 &&
               bc::as_text(v2->payload_bytes()) == layer);
}

void binary_key_order() {
    // BEP 3 and BEP 52, bencoding. Compare octets including a leading NUL.
    constexpr auto wire =
        "d2:\0\x7f"
        "1:a2:\0\x80"
        "1:be"sv;
    constexpr auto reversed =
        "d2:\0\x80"
        "1:b2:\0\x7f"
        "1:ae"sv;
    check_document(wire);
    auto const rejected = bc::validate_canonical(bc::as_bytes(reversed));
    BOOST_TEST(!rejected && rejected.error().code == bc::errc::unordered_dictionary_keys);
    std::array<std::byte, wire.size()> out{};
    bc::span_sink sink(out);
    bc::encoder encoder(sink);
    BOOST_TEST(encoder.begin_object().has_value());
    BOOST_TEST(encoder.key("\0\x7f"sv).has_value());
    BOOST_TEST(encoder.bytes(bc::as_bytes("a")).has_value());
    BOOST_TEST(encoder.key("\0\x80"sv).has_value());
    BOOST_TEST(encoder.bytes(bc::as_bytes("b")).has_value());
    BOOST_TEST(encoder.end_object().has_value());
    BOOST_TEST(encoder.finish().has_value());
    BOOST_TEST(bc::as_text(out) == wire);
}

}  // namespace

int main() {
    metadata_suffix();
    ping_response();
    immutable_put();
    hybrid_torrent();
    binary_key_order();
    return boost::report_errors();
}
