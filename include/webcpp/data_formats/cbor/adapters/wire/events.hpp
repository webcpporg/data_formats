// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_EVENTS_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/header.hpp>
#include <webcpp/data_formats/cbor/detail/numeric.hpp>
#include <webcpp/data_formats/cbor/detail/profile.hpp>
#include <webcpp/data_formats/cbor/diagnostic.hpp>
#include <webcpp/data_formats/cbor/events.hpp>

#include <webcpp/wire/event.hpp>

#include <boost/assert.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace webcpp::data_formats::cbor::adapters {

/** The wire::event subtype of a CBOR simple value, the major type 7.

    A simple value without a generic model (codes 0 to 19 and 32 to 255) is a
    wire::event_kind::native event with this subtype, the code in `argument`
    and its exact one or two encoded bytes in `data`.
*/
inline constexpr std::int64_t simple_value_subtype = 7;

namespace detail {

/** The exact encoding of every simple value code, in static storage. */
inline constexpr auto simple_encodings = [] {
    std::array<std::array<std::byte, 2>, 256> table{};
    for (unsigned code = 0; code < table.size(); ++code) {
        if (code < 24) {
            table[code][0] = static_cast<std::byte>(0xe0U | code);
        } else {
            table[code][0] = std::byte{0xf8};
            table[code][1] = static_cast<std::byte>(code);
        }
    }
    return table;
}();

/** Translate native CBOR events into generic Wire events, one at a time.

    Each native event yields at most one generic event, so a consumer that
    stops after a generic event stops the parser after exactly that native
    event. The translation:
    - document boundaries, chunk boundaries and the end of a definite string
      yield nothing;
    - a tag yields `tag` with the number in `argument`;
    - integers yield `integer` with the sign and the argument;
    - a float yields `floating` with `width` 16, 32 or 64, the raw bits in
      `argument` and the exactly widened value in `number`;
    - booleans, null and undefined yield their kinds; any other simple value
      yields `native` with simple_value_subtype;
    - a definite text or byte string yields `text` or `bytes` per payload
      fragment; the fragment that completes it is final (`partial` false), and
      an empty one yields a single final empty event. `count` is its length;
    - an indefinite string yields an empty partial event at its header, a
      partial event per payload fragment and a final empty event at its break,
      so its first event is always partial;
    - containers yield begin and end events with the declared count.
    An overlong integer, tag or definite length sets `non_preferred` on the
    corresponding event, including each fragment of a definite string.
    Positions and depths are computed from the containers. Storage is bounded
    by Traits::max_depth; the translator never allocates.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class event_translator {
    struct frame {
        bool map{};
        bool value_pending{};
        std::uint64_t index{};
    };

    struct string_state {
        bool open{};
        bool bytes{};
        bool definite{};
        bool non_preferred{};
        std::uint64_t declared{};
        std::uint64_t received{};
        std::uint64_t chunk{};
        std::size_t header{};
    };

    std::array<frame, Traits::max_depth> frames_{};
    std::size_t depth_{};
    string_state string_{};

    [[nodiscard]] wire::position where() const noexcept {
        if (depth_ == 0) {
            return wire::position::root;
        }
        auto const& top = frames_[depth_ - 1];
        if (!top.map) {
            return wire::position::element;
        }
        return top.value_pending ? wire::position::value : wire::position::key;
    }

    void annotate(wire::event& e) const noexcept {
        e.depth = static_cast<std::uint32_t>(depth_);
        e.where = where();
    }

    wire::event fragment(std::span<std::uint8_t const> data, event_location location) {
        wire::event e{};
        e.kind = string_.bytes ? wire::event_kind::bytes : wire::event_kind::text;
        e.data = std::as_bytes(data);
        e.offset = location.offset;
        string_.received += data.size();
        if (string_.definite) {
            e.non_preferred = string_.non_preferred;
            e.count = string_.declared;
            e.partial = string_.received < string_.declared;
        } else {
            e.partial = true;
        }
        annotate(e);
        return e;
    }

    wire::event simple(std::uint8_t code, std::size_t offset) noexcept {
        wire::event e{};
        e.kind = wire::event_kind::native;
        e.subtype = simple_value_subtype;
        e.argument = code;
        e.offset = offset;
        // Static storage keeps the payload valid however the producer is copied.
        auto const& encoding = simple_encodings[code];
        e.data = code < 24 ? std::span(encoding).first(1) : std::span(encoding).first(2);
        annotate(e);
        return e;
    }

    /** The generic event of a string boundary or payload fragment, if any. */
    std::optional<wire::event> string_event(basic_event_view<Traits> const& native) {
        using kind = event_kind;
        auto const location = native.location();
        wire::event e{};
        e.offset = location.offset;
        switch (native.type()) {
            case kind::begin_text:
            case kind::begin_bytes: {
                auto const count = *native.as_count();
                string_ = {
                    .open = true,
                    .bytes = native.type() == kind::begin_bytes,
                    .definite = count.has_value(),
                    .non_preferred = location.non_preferred,
                    .declared = count.value_or(0),
                    .header = location.offset,
                };
                if (string_.definite) {
                    return std::nullopt;
                }
                e.kind = string_.bytes ? wire::event_kind::bytes : wire::event_kind::text;
                e.partial = true;
                break;
            }
            case kind::end_text_chunk:
            case kind::end_bytes_chunk: ++string_.chunk; return std::nullopt;
            case kind::text_part: {
                auto const part = *native.as_text_part();
                return fragment({reinterpret_cast<std::uint8_t const*>(part.data()), part.size()},
                                location);
            }
            case kind::bytes_part: return fragment(*native.as_bytes_part(), location);
            case kind::end_text:
            case kind::end_bytes: {
                auto const closed = string_;
                string_ = {};
                if (closed.definite && closed.declared != 0) {
                    return std::nullopt;
                }
                e.kind = closed.bytes ? wire::event_kind::bytes : wire::event_kind::text;
                if (closed.definite) {
                    e.non_preferred = closed.non_preferred;
                    e.count = 0;
                    e.offset = closed.header;
                } else {
                    // The break byte precedes the reported end offset.
                    e.offset = location.offset - 1;
                }
                break;
            }
            default: return std::nullopt;
        }
        annotate(e);
        return e;
    }

    /** The width in bits of an IEEE encoding. */
    static std::uint8_t width_of(float_width width) noexcept {
        switch (width) {
            case float_width::binary16: return 16;
            case float_width::binary32: return 32;
            case float_width::binary64: return 64;
        }
        return 64;
    }

public:
    /** Form one integer event for a whole-input read. */
    [[nodiscard]] wire::event integer(bytes_view input,
                                      cbor::detail::header const& head) const noexcept {
        wire::event result{};
        result.kind = wire::event_kind::integer;
        result.negative = head.major == 1;
        result.argument = head.argument;
        result.offset = head.start;
        result.non_preferred = !cbor::detail::preferred_argument(input, head.start);
        annotate(result);
        return result;
    }

    /** Translate a complete definite text string including its original width flag. */
    [[nodiscard]] wire::event text(bytes_view data, event_location location) const noexcept {
        wire::event result{};
        result.kind = wire::event_kind::text;
        result.data = std::as_bytes(data);
        result.offset = location.offset;
        result.non_preferred = location.non_preferred;
        result.count = data.size();
        annotate(result);
        return result;
    }

    /** Translate one accepted native event.

        Structural state that does not depend on the consumer (string state
        and the closing of containers) is updated here; commit records the
        consumer's acceptance.
        @param native An event of a parser or cursor over one input.
        @return The generic event, or nullopt when the native event has none.
    */
    std::optional<wire::event> translate(basic_event_view<Traits> const& native) {
        using kind = event_kind;
        auto const location = native.location();
        wire::event e{};
        e.offset = location.offset;
        e.non_preferred = location.non_preferred;
        switch (native.type()) {
            case kind::document_begin: reset(); return std::nullopt;
            case kind::document_end: return std::nullopt;
            case kind::tag:
                e.kind = wire::event_kind::tag;
                e.argument = *native.as_uint64();
                break;
            case kind::unsigned_integer:
            case kind::negative_integer:
                e.kind = wire::event_kind::integer;
                e.negative = native.type() == kind::negative_integer;
                e.argument = *native.as_uint64();
                break;
            case kind::floating_point: {
                auto const bits = *native.as_float_bits();
                e.kind = wire::event_kind::floating;
                e.width = width_of(bits.width);
                e.argument = bits.bits;
                e.number = cbor::detail::as_double(bits);
                break;
            }
            case kind::boolean:
                e.kind = wire::event_kind::boolean;
                e.argument = *native.as_bool() ? 1 : 0;
                break;
            case kind::null: e.kind = wire::event_kind::null; break;
            case kind::undefined: e.kind = wire::event_kind::undefined; break;
            case kind::simple: return simple(*native.as_simple(), location.offset);
            case kind::begin_array:
            case kind::begin_map:
                e.kind = native.type() == kind::begin_array ? wire::event_kind::begin_array
                                                            : wire::event_kind::begin_map;
                e.count = *native.as_count();
                break;
            case kind::end_array:
            case kind::end_map:
                BOOST_ASSERT(depth_ != 0);
                --depth_;
                e.kind = native.type() == kind::end_array ? wire::event_kind::end_array
                                                          : wire::event_kind::end_map;
                break;
            default: return string_event(native);
        }
        annotate(e);
        return e;
    }

    /** Record that the consumer accepted an event.
        @param e The event most recently returned by translate.
    */
    void commit(wire::event const& e) noexcept {
        switch (e.kind) {
            case wire::event_kind::begin_array:
            case wire::event_kind::begin_map:
                BOOST_ASSERT(depth_ < frames_.size());
                frames_[depth_++] = {.map = e.kind == wire::event_kind::begin_map};
                return;
            case wire::event_kind::tag: return;
            default:
                if (!e.partial) {
                    complete();
                }
        }
    }

    /** Complete one value at the current position, for a skipped container. */
    void complete() noexcept {
        if (depth_ == 0) {
            return;
        }
        auto& parent = frames_[depth_ - 1];
        if (parent.map && !parent.value_pending) {
            parent.value_pending = true;
        } else {
            parent.value_pending = false;
            ++parent.index;
        }
    }

    /** A conversion diagnostic at a native location with the current path.
        @param code Consumer failure.
        @param location Location of the rejected native event.
        @return An owned diagnostic with stage conversion.
    */
    [[nodiscard]] basic_diagnostic<Traits> failure(boost::system::error_code code,
                                                   event_location location) const {
        basic_diagnostic<Traits> result;
        result.code = code;
        result.stage = error_stage::conversion;
        result.offset = location.offset;
        result.item_offset = location.item_offset;
        for (std::size_t i = 0; i < depth_; ++i) {
            auto const& current = frames_[i];
            if (!current.map) {
                result.append({path_kind::array_element, current.index});
            } else {
                auto const side = current.value_pending ? path_kind::map_value : path_kind::map_key;
                result.append({side, current.index});
            }
        }
        if (string_.open && !string_.definite) {
            result.append({path_kind::string_chunk, string_.chunk});
        }
        return result;
    }

    /** Forget all state. */
    void reset() noexcept {
        depth_ = 0;
        string_ = {};
    }
};

}  // namespace detail

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_EVENTS_HPP
