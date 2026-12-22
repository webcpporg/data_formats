// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_RECORD_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_RECORD_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/diagnostic.hpp>
#include <webcpp/data_formats/bencode/types.hpp>

#include <webcpp/wire/destination.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/names.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/describe.hpp>
#include <boost/mp11.hpp>
#include <boost/variant2/variant.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::bencode::adapters {

/** Override the wire key for one described data member.

    Specialize this variable template in a header before the first use of
    the enclosing type. The default null view selects the Boost.Describe
    name. A non-null view selects its exact bytes, including an empty name.
    Effective keys must be unique within each record. The same key is used
    by incremental input, view projection, serialization and Codecs.
    @tparam Member Pointer to a described public data member.
*/
template <auto Member>
inline constexpr std::string_view field_name{};

namespace detail {
namespace bd = boost::describe;
namespace mp = boost::mp11;
/** Error code shared by typed handlers and projection. */
using code = boost::system::error_code;

/** Integer field with at most 64 bits. */
template <class T>
concept number = bencode::integer_target<T> && sizeof(T) <= 8;

/** Bind Bencode to the shared Wire schema, ordering and destination rules.

    Keys are binary strings. Leaves are integers up to 64 bits and octet
    strings. A record is a closed, nonempty dictionary in unsigned byte
    order. Shared conditions keep the Bencode codes documented by B16 and B21.
*/
struct wire_binding {
    /** The Bencode override wins over webcpp::wire::field_name. */
    template <auto Member>
    static constexpr std::string_view override_name = field_name<Member>;
    /** Integers and octet strings convert directly. */
    template <class T>
    static constexpr bool leaf = number<T> || std::same_as<T, std::string>;
    /** Dynamic dictionaries have arbitrary binary keys. */
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;
    /** A described record has at least one member. */
    static constexpr bool allow_empty_records = false;
    /** Generic input: record keys arrive as byte strings. */
    static constexpr wire::event_kind record_key_kind = wire::event_kind::bytes;
    /** Generic input: a byte string fills std::string with its octets. */
    static constexpr bool strings_accept_bytes = true;
    /** Generic input: text from another format fills std::string with its octets. */
    static constexpr bool strings_accept_text = true;

    /** Keep the Bencode error domain. */
    static code error(wire::errc why) noexcept {
        switch (why) {
            case wire::errc::type_mismatch: return errc::type_mismatch;
            case wire::errc::integer_overflow: return errc::integer_overflow;
            case wire::errc::sink_rejected: return errc::sink_error;
            case wire::errc::invalid_state: return errc::invalid_state;
            case wire::errc::insufficient_buffer: return errc::insufficient_buffer;
            case wire::errc::output_limit_exceeded: return errc::output_limit_exceeded;
            default: return errc::conversion_failed;
        }
    }
};

/** Public data members explicitly listed by the application. */
template <class R>
using fields = bd::describe_members<R, bd::mod_public>;

/** Insertion response whose success convention the adapter understands. */
template <class R>
concept insertion_result = wire::insertion_result<R>;

/** Read-only traversal must expose stable elements, including map entries. */
template <class T>
concept stable_range = wire::stable_range<T>;

/** A map must expose both parts by reference and report key collisions. */
template <class T>
concept unique_map = wire::fillable_map<T> && std::same_as<typename T::key_type, std::string>;

/** Value with a finite, unambiguous mapping to Bencode. */
template <class T>
concept source = wire::source_for<T, wire_binding>;

/** Value whose entire schema supports checked assignment and insertion. */
template <class T>
concept destination = wire::destination_for<T, wire_binding>;

/** Statically described dictionary. */
template <class T>
concept record = wire::record_for<T, wire_binding>;

/** Dictionary whose keys come from the input or application. */
template <class T>
concept mapping = wire::map_for<T, wire_binding>;

/** A sequence is distinct from byte strings and both dictionary forms. */
template <class T>
concept sequence = wire::sequence_for<T, wire_binding>;

/** Canonical field order and dispatch shared by the typed adapters. */
template <record R>
struct schema {
    /** The shared compile-time layout. */
    using layout = wire::record_schema<R, wire_binding>;
    /** Number of required dictionary entries. */
    static constexpr auto count = layout::count;
    /** Declaration indices in canonical byte order. */
    static constexpr auto const& order = layout::permutation(wire::key_order::bytewise);
    /** Required keys in wire order. */
    static constexpr auto names = [] {
        std::array<std::string_view, count> result{};
        for (std::size_t i = 0; i < count; ++i) {
            result[i] = layout::declared[order[i]];
        }
        return result;
    }();

    /** Apply a callback to the member at a valid position in wire order. */
    template <class U, class F>
    static decltype(auto) visit(U& r, std::size_t i, F&& f) {
        return layout::visit(r, order[i], std::forward<F>(f));
    }
};

/** Hold state only for the active member of an input or output record. */
template <record T, template <class> class State>
class field_state {
    template <class D>
    using state = State<std::remove_cvref_t<decltype(std::declval<T&>().*D::pointer)>>;
    using types = mp::mp_unique<mp::mp_transform<state, fields<T>>>;
    using alternatives = mp::mp_push_front<types, boost::variant2::monostate>;
    mp::mp_rename<alternatives, boost::variant2::variant> active_;

public:
    /** Start or resume work on the current field. */
    template <class M>
    State<M>& get() {
        if (auto* current = boost::variant2::get_if<State<M>>(&active_)) {
            return *current;
        }
        return active_.template emplace<State<M>>();
    }

    /** Release transient state before moving to the next field. */
    void finish() { active_.template emplace<0>(); }
};

/** Prepare a root collection. Records and scalars are staged until complete. */
template <destination T>
void start(T& out) {
    wire::start<wire_binding>(out);
}

/** Insert one complete map entry without silently replacing an equivalent key. */
template <mapping T>
bool insert_entry(T& out, std::string key, typename T::mapped_type&& value, code& ec) {
    return wire::insert_entry<wire_binding>(out, std::move(key), std::move(value), ec);
}

/** Store a complete row and report any rejected insertion. */
template <destination T, class V>
bool commit(T& out, V&& v, code& ec) {
    return wire::commit<wire_binding>(out, std::forward<V>(v), ec);
}
}  // namespace detail
}  // namespace webcpp::data_formats::bencode::adapters
#endif
