// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_PARSER_FOR_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_PARSER_FOR_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/adapters/binding.hpp>
#include <webcpp/data_formats/message_pack/basic_parser.hpp>
#include <webcpp/data_formats/message_pack/detail/machine.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/project.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <concepts>
#include <cstddef>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::message_pack {

namespace adapters::detail {

/** A parser handler that fills a destination through wire::typed_reader.

    Each native event is projected onto the shared Wire model and offered
    to a typed reader, created afresh at the first event of every root, so
    a reset parser fills the destination again. No index is built and no
    payload is copied beyond the destination itself.
    @tparam T Destination type.
    @tparam Text How std::string treats the bytes of a str.
*/
template <class T, text_policy Text, bool Reuse = false>
    requires wire_destination<T, Text>
class into_handler {
    T* out_;
    wire::project_options mapping_;
    std::optional<wire::typed_reader<T, basic_binding<Text>, Reuse>> reader_;

public:
    /** Borrow a destination across parser resets.
        @param out Destination kept alive and disjoint from the input.
        @param mapping Policy for record keys the destination does not describe.
    */
    explicit into_handler(T* out, wire::project_options mapping = {}) noexcept
        : out_(out), mapping_(mapping) {}

    /** Offer one native event to the typed reader.
        @param e Event whose payload is valid during the call.
        @param ec Set to the mapping failure.
        @return False on failure.
    */
    bool on_event(event const& e, boost::system::error_code& ec) {
        if (out_ == nullptr) {
            ec = make_error_code(errc::invalid_argument);
            return false;
        }
        bool const closing = e.kind == event_kind::end_array || e.kind == event_kind::end_map;
        if (e.where == position::root && !closing && e.fragment_offset == 0) {
            reader_.emplace(*out_, mapping_);
        }
        if (!reader_) {
            ec = make_error_code(errc::invalid_state);
            return false;
        }
        (*reader_)(e.to_wire(), ec);
        return !ec;
    }

    /** Whether the destination received a complete root.
        @return True after the root's last event was accepted.
    */
    [[nodiscard]] bool done() const noexcept { return reader_ && reader_->done(); }
};

}  // namespace adapters::detail

/** An incremental MessagePack parser that fills an application value.

    Construct it with the read options, a pointer to the destination and an
    optional mapping policy, then write fragments of any size: each write
    consumes what it can and stops at the end of one root, as basic_parser
    does. A root sequence or map is cleared at its first event and receives
    complete entries one at a time; a record or scalar is assigned when it
    is complete. After reset() the next root fills the destination again.
    The first failure is sticky, located by error_offset().
    @tparam T Destination type.
    @tparam Text How std::string treats the bytes of a str.
*/
template <class T, text_policy Text = text_policy::utf8>
    requires adapters::wire_destination<T, Text>
using parser_for = basic_parser<adapters::detail::into_handler<T, Text>>;

namespace adapters::detail {

/** Read exactly one root into the destination supplied by Codecs. */
template <text_policy Text = text_policy::utf8, adapters::wire_destination<Text> T>
void read_complete(T& out, byte_view input, boost::system::error_code& ec,
                   parse_options const& options = parse_options(),
                   wire::project_options mapping = {}) {
    using message_pack::detail::outcome;
    message_pack::detail::machine decoder(options);
    auto next = [&](bool /*unused*/, boost::system::error_code& error) -> wire::event {
        // Container ends can arrive with no input left.
        auto const step = decoder.next(input, true);
        if (step.what != outcome::event) {
            error =
                make_error_code(step.what == outcome::failed ? decoder.error() : errc::incomplete);
            return {};
        }
        input = input.subspan(step.consumed);
        return decoder.current().to_wire();
    };
    wire::read_value<basic_binding<Text>>(out, next, ec, mapping);
    if (ec) {
        return;
    }
    if (!decoder.complete()) {
        ec = make_error_code(errc::incomplete);
    } else if (!input.empty()) {
        ec = make_error_code(errc::trailing_data);
    }
}

}  // namespace adapters::detail

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_PARSER_FOR_HPP
