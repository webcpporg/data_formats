// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_EVENTS_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_EVENTS_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <webcpp/data_formats/bencode/options.hpp>

namespace webcpp::data_formats::bencode {

/** Reader events for documents, scalar fragments, whole keys and containers. */
enum class event_kind {
    /** Start reading a root. */
    document_begin,
    /** The root has ended, pending end-of-input confirmation in document mode. */
    document_end,
    /** An integer marker has been read. */
    integer_begin,
    /** A nonempty fragment of the decimal, including its sign when present. */
    integer_part,
    /** The integer terminator has been read. */
    integer_end,
    /** A string length and separator have been read. */
    bytes_begin,
    /** A nonempty fragment of a string payload. */
    bytes_part,
    /** The complete declared payload has been read, including an empty one. */
    bytes_end,
    /** A whole dictionary key, after checking its order. */
    key,
    /** An opening array marker. */
    array_begin,
    /** A closing array marker with its element count. */
    array_end,
    /** An opening dictionary marker. */
    dictionary_begin,
    /** A closing dictionary marker with its pair count. */
    dictionary_end,
};

/** A provisional observation that cannot establish document validity on its own. */
struct event {
    /** Which callback the parser is delivering. */
    event_kind type{};
    /** Key bytes or a scalar fragment, valid only through the callback.

        Integer parts together preserve the sign and every digit. */
    byte_view data{};
    /** Absolute byte offset of the opening marker or first length digit. */
    std::size_t begin{};
    /** Exclusive physical input position reached by this event. */
    std::size_t end{};
    /** Original start of the scalar payload, including a possible minus sign. */
    std::size_t payload{};
    /** Elements or pairs at container end, declared byte count for keys and strings. */
    std::size_t count{};
    /** Redundant leading zero in the length of this key or byte string. */
    bool nonminimal{};
};

/** Handler action after accepting an event. */
enum class flow {
    /** Accept the event and continue. */
    next,
    /** Stop processing with a terminal handler failure. */
    stop,
};

/** The next action available to a caller supplying input. */
enum class parse_status {
    /** Supply more bytes or signal the end of input. */
    need_input,
    /** One root is complete and the selected framing policy was satisfied. */
    item_complete,
};

/** Progress on one call. */
struct progress {
    /** Bytes accepted from this argument, leaving any suffix to the caller. */
    std::size_t consumed{};
    /** Whether the root has completed. */
    parse_status status{};
};

/** A synchronous receiver for provisional Bencode events.

    A receiver may copy the data, or process it before returning. It must
    preserve the input and workspace and must not reenter the reader.
    @tparam H A callable with a result for each read-only event.
*/
template <class H>
concept event_handler_for = requires(H& h, event const& e) {
    { h(e) } -> std::same_as<result<flow>>;
};

/** One slot of caller-supplied storage per simultaneously open container.

    The parser initializes every slot before use. Its contents are private. */
struct parser_frame {
    /** Array or dictionary. */
    kind type;
    /** Opening delimiter position. */
    std::size_t begin;
    /** Completed elements or pairs. */
    std::size_t count;
    /** Previous key's payload offset in the stable source, if any. */
    std::size_t previous_offset;
    /** Previous key length in the corresponding storage. */
    std::size_t previous_size;
    /** A dictionary key has arrived and still needs its value. */
    bool pending;
};

/** Exclusive frame storage disjoint from the input.

    Keep it alive through the entire single-buffer read or for the lifetime
    of a basic_parser, including resets.
    Stable readers borrow keys. A structural parser forwards their fragments.
*/
struct parser_workspace {
    /** One slot per open array or dictionary. */
    std::span<parser_frame> frames{};
};

}  // namespace webcpp::data_formats::bencode

#endif
