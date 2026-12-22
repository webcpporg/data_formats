// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/detail/reader.hpp>
#include <webcpp/data_formats/bson/detail/machine.hpp>
#include <webcpp/data_formats/cbor/detail/header.hpp>
#include <webcpp/data_formats/csv/detail/machine.hpp>
#include <webcpp/data_formats/message_pack/detail/machine.hpp>
#include <webcpp/data_formats/ubjson/detail/machine.hpp>

#include <boost/core/lightweight_test.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace df = webcpp::data_formats;
namespace be = df::bencode;
using namespace std::string_view_literals;

struct scripted_handler {
    std::vector<be::event_kind> trace;
    bool refuse = true;

    be::result<be::flow> operator()(be::event const& e) {
        trace.push_back(e.type);
        if (refuse && e.type == be::event_kind::integer_begin) {
            return be::flow::stop;
        }
        return be::flow::next;
    }
};

void handler_boundary() {
    using kind = be::event_kind;
    auto const input = be::as_bytes("i7e");
    scripted_handler handler;
    be::detail::reader<scripted_handler> reader(handler, be::parse_options(),
                                                be::parser_workspace(), input);
    auto const first = reader.consume(input, true);
    BOOST_TEST(!first && first.error().code == be::errc::handler_error);
    BOOST_TEST(!reader.consume(input, true));
    std::vector const refused{kind::document_begin, kind::integer_begin};
    BOOST_TEST(handler.trace == refused);
    handler.refuse = false;
    handler.trace.clear();
    reader.reset();
    BOOST_TEST(reader.consume(input, true));
    std::vector const full{
        kind::document_begin, kind::integer_begin, kind::integer_part,
        kind::integer_end,    kind::document_end,
    };
    BOOST_TEST(handler.trace == full);
}

// The reader requests exactly the bytes of the head. Any attempt to read a payload fails.
struct header_source {
    std::array<std::uint8_t, 3> data{0x59, 0x01, 0x02};
    mutable std::array<unsigned, 3> reads{};

    [[nodiscard]] std::size_t size() const noexcept { return data.size(); }

    std::uint8_t operator[](std::size_t index) const {
        if (index >= size()) {
            BOOST_ERROR("read outside the input header");
            return 0;
        }
        ++reads[index];
        return data[index];
    }
};

void header_budget() {
    namespace cbor = df::cbor;
    header_source const source;
    cbor::detail::traversal_state work;
    cbor::read_options options;
    options.max_items = 1;
    auto const head =
        cbor::detail::read_wire_header<cbor::default_traits>(source, 0, options, work);
    BOOST_TEST(head && head->argument == 258 && head->payload == 3);
    BOOST_TEST_EQ(work.examined, 1u);
    auto const reads = source.reads;
    BOOST_TEST(reads[0] && reads[1] && reads[2]);
    auto const again =
        cbor::detail::read_wire_header<cbor::default_traits>(source, 0, options, work);
    BOOST_TEST(!again && again.error().code == cbor::errc::size_limit);
    BOOST_TEST(source.reads == reads);
}

void split_document_length() {
    namespace bson = df::bson;
    using status = bson::detail::step_status;
    bson::detail::machine reader(bson::parse_options(), std::pmr::null_memory_resource());
    bson::event event;
    constexpr std::array<std::byte, 5> empty{std::byte{5}};
    bson::byte_view const bytes(empty);
    for (std::size_t offset = 0; offset < 3; ++offset) {
        auto const part = reader.step(bytes.subspan(offset, 1), false, event);
        BOOST_TEST(part.status == status::need_more);
        BOOST_TEST_EQ(part.consumed, 1u);
        BOOST_TEST(!reader.at_root());
    }
    auto const head = reader.step(bytes.subspan(3), true, event);
    BOOST_TEST(head.status == status::event && head.consumed == 1);
    BOOST_TEST(event.kind == bson::event_kind::document_begin);
    BOOST_TEST_EQ(event.length, 5u);
    auto const end = reader.step(bytes.last(1), true, event);
    BOOST_TEST(end.status == status::event && end.consumed == 1);
    BOOST_TEST(event.kind == bson::event_kind::document_end);
    BOOST_TEST_EQ(event.length, 5u);
    BOOST_TEST(reader.done());
    BOOST_TEST_EQ(reader.position(), bytes.size());
    reader.restart();
    BOOST_TEST(reader.at_root());
    auto const bad = reader.step(bytes.first(4), true, event);
    BOOST_TEST(bad.status == status::failed);
    BOOST_TEST(reader.error() == bson::errc::document_overrun);
    BOOST_TEST_EQ(reader.error_offset(), bytes.size());
    BOOST_TEST_EQ(reader.step(bytes, true, event).consumed, 0u);
    reader.reset();
    BOOST_TEST(reader.at_root() && !reader.failed());
    BOOST_TEST_EQ(reader.position(), 0u);
}

void partial_number() {
    namespace mp = df::message_pack;
    using mp::detail::outcome;
    mp::detail::machine reader({});
    reader.reset(50);
    constexpr std::array input{std::byte{0xcd}, std::byte{1}, std::byte{2}};
    mp::byte_view const bytes(input);
    auto const prefix = reader.next(bytes.first(2), false);
    BOOST_TEST(prefix.what == outcome::need_input && prefix.consumed == 2);
    BOOST_TEST_EQ(reader.position(), 52u);
    auto const suffix = reader.next(bytes.last(1), true);
    BOOST_TEST(suffix.what == outcome::event && suffix.completes_root && suffix.consumed == 1);
    BOOST_TEST(reader.current().kind == mp::event_kind::integer);
    BOOST_TEST(!reader.current().negative);
    BOOST_TEST_EQ(reader.current().bits, 258u);
    BOOST_TEST_EQ(reader.current().offset, 50u);
    BOOST_TEST(reader.next(bytes, true).what == outcome::complete);
    BOOST_TEST_EQ(reader.position(), 53u);
    reader.reset(53);
    BOOST_TEST(reader.next(bytes.first(2), true).what == outcome::failed);
    BOOST_TEST(reader.error() == mp::errc::incomplete);
    auto const offset = reader.error_offset();
    BOOST_TEST_EQ(offset, 53u);
    auto const refused = reader.next(bytes, true);
    BOOST_TEST(refused.what == outcome::failed && refused.consumed == 0);
    BOOST_TEST_EQ(reader.error_offset(), offset);
}

void bulk_bytes() {
    namespace ub = df::ubjson;
    using reader = ub::detail::machine;
    reader parser({});
    BOOST_TEST_EQ(parser.take_bytes(1), 0u);
    auto const head = be::as_bytes("[$U#U\x03");
    auto const start = parser.next(head, false);
    BOOST_TEST(start.result == reader::status::event && start.consumed == head.size());
    BOOST_TEST(parser.current().kind == ub::event_kind::array_begin);
    BOOST_TEST_EQ(parser.take_bytes(1), 1u);
    BOOST_TEST_EQ(parser.take_bytes(99), 2u);
    BOOST_TEST_EQ(parser.take_bytes(1), 0u);
    auto const end = parser.next({}, true);
    BOOST_TEST(end.result == reader::status::event && end.consumed == 0);
    BOOST_TEST(parser.current().kind == ub::event_kind::array_end);
    BOOST_TEST_EQ(parser.offset(), head.size() + 3);
    parser.reset();
    BOOST_TEST(parser.idle() && parser.offset() == 0);
    BOOST_TEST(parser.next(head, false).result == reader::status::event);
    BOOST_TEST_EQ(parser.take_bytes(2), 2u);
    BOOST_TEST(parser.next({}, true).result == reader::status::failed);
    BOOST_TEST_EQ(parser.take_bytes(1), 0u);
    BOOST_TEST_EQ(parser.error_offset(), head.size() + 2);
}

void reset_after_quote() {
    namespace csv = df::csv;
    csv::detail::machine reader(csv::parse_options(), std::pmr::null_memory_resource());
    auto input = "\"open"sv;
    for (int calls = 0; calls < 12 && !reader.failed(); ++calls) {
        auto const part = reader.next(input, true);
        if (part.consumed > input.size()) {
            BOOST_ERROR("consumed more bytes than supplied");
            return;
        }
        input.remove_prefix(part.consumed);
    }
    BOOST_TEST(reader.failed());
    auto const code = reader.failure().code;
    BOOST_TEST(code == csv::errc::unterminated_quote);
    BOOST_TEST_EQ(reader.failure().where.offset, 0u);
    auto const refused = reader.next("ok", true);
    BOOST_TEST(refused.what == csv::detail::signal::error && refused.consumed == 0);
    BOOST_TEST(reader.failure().code == code);
    reader.reset();
    BOOST_TEST(!reader.failed() && !reader.finished());
    BOOST_TEST_EQ(reader.location().offset, 0u);
    std::string recovered;
    input = "ok\r\n"sv;
    for (int calls = 0; calls < 12 && !reader.finished(); ++calls) {
        auto const part = reader.next(input, true);
        if (part.what != csv::detail::signal::event || part.consumed > input.size()) {
            BOOST_ERROR("valid record failed after reset");
            return;
        }
        if (reader.current().kind == csv::event_kind::field_part ||
            reader.current().kind == csv::event_kind::field_end) {
            recovered += reader.current().data;
        }
        input.remove_prefix(part.consumed);
    }
    BOOST_TEST_EQ(recovered, "ok");
    BOOST_TEST(input.empty() && reader.finished());
}

}  // namespace

int main() {
    handler_boundary();
    header_budget();
    split_document_length();
    partial_number();
    bulk_bytes();
    reset_after_quote();
    return boost::report_errors();
}
