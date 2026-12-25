// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_EMIT_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_EMIT_HPP
#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/adapters/record.hpp>

#include <webcpp/wire/output.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::bencode {
namespace adapters::detail {

/** Present a Bencode encoder as a Wire structural writer.

    Every Wire operation maps to exactly one encoder operation, so a
    traversal step still submits one encoder operation. Records and maps
    are dictionaries, sequences are lists. A complete write uses the fixed
    schema order for records. The encoder checks all dynamic keys.
    @tparam Encoder A Bencode encoder over any sink.
*/
template <class Encoder>
struct wire_writer {
    /** Use the same fixed permutation for complete and resumable writes. */
    using static_record_names = std::integral_constant<wire::key_order, wire::key_order::bytewise>;

    /** Encoder borrowed for one step. */
    Encoder& out;

    /** Open a described record. */
    result<void> begin_record(std::size_t /*count*/) { return out.begin_object(); }

    /** Write a record key. */
    result<void> field(std::string_view name) { return out.key(name); }

    /** Submit the resolved name of a statically selected member. */
    template <class Layout, std::size_t Index>
    result<void> static_field() {
        static_assert(Layout::unique);
        return out.write_key(as_bytes(Layout::declared[Index]), true);
    }

    /** Close a described record. */
    result<void> end_record() { return out.end_object(); }

    /** Open a list. */
    result<void> begin_sequence(std::optional<std::size_t> /*count*/) { return out.begin_array(); }

    /** Close a list. */
    result<void> end_sequence() { return out.end_array(); }

    /** Open a dynamic dictionary. */
    result<void> begin_map(std::optional<std::size_t> /*count*/) { return out.begin_object(); }

    /** Close a dynamic dictionary. */
    result<void> end_map() { return out.end_object(); }

    /** Write a dynamic binary key. */
    result<void> map_key(std::string const& key) { return out.key(key); }

    /** Write an integer or an octet string. */
    template <class T>
    result<void> leaf(T const& value) {
        if constexpr (number<T>) {
            return out.integer(value);
        } else {
            return out.bytes(as_bytes(value));
        }
    }

    /** Sort dynamic keys as unsigned bytes. */
    static bool map_key_less(std::string const& a, std::string const& b) noexcept {
        return wire::compare_bytes(a, b) < 0;
    }
};

}  // namespace adapters::detail

/** Bind a scalar, described record, sequence or map for canonical traversal.

    Keep the source and all referenced elements alive and unchanged until the
    traversal finishes or is abandoned. Array order follows iteration. Record
    fields use compile-time byte order. A map with n entries uses O(n) borrowed
    pointers and O(n log n) comparisons, or O(n) comparisons if already ordered.
    No cursor step builds a document. Allocation and iterator exceptions propagate.
    Application overloads of bencode_cursor are found by argument-dependent
    lookup and must perform one encoder operation per successful step.
    The traversal is the shared webcpp::wire::output_traversal.
    @tparam T Supported application source type.
    @param source Borrowed root, kept alive and unchanged until completion.
    @return A stateful cursor for one canonical traversal.
*/
template <adapters::detail::source T>
auto bencode_cursor(T const& source) {
    return [state = wire::output_traversal<T, adapters::detail::wire_binding>(source)](
               auto& writer) mutable {
        adapters::detail::wire_writer<std::remove_reference_t<decltype(writer)>> w{writer};
        return state(w);
    };
}
}  // namespace webcpp::data_formats::bencode
#endif
