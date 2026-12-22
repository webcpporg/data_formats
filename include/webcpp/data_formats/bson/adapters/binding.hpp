// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_ADAPTERS_BINDING_HPP
#define WEBCPP_DATA_FORMATS_BSON_ADAPTERS_BINDING_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/types.hpp>
#include <webcpp/data_formats/detail/utf8.hpp>

#include <webcpp/wire/error.hpp>
#include <webcpp/wire/event.hpp>
#include <webcpp/wire/input.hpp>
#include <webcpp/wire/names.hpp>
#include <webcpp/wire/schema.hpp>

#include <boost/system/error_code.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::bson::adapters {

/** Override the BSON field name of one described data member.

    The default null view defers to webcpp::wire::field_name and then to the
    described identifier. A non-null view is the exact element name; it must
    be UTF-8 without 0x00, checked at compile time. Specialize it before the
    first use of the enclosing type.
    @tparam Member Pointer to a described public data member.
*/
template <auto Member>
inline constexpr std::string_view field_name{};

namespace detail {

/** Error code shared by the typed operations. */
using code = boost::system::error_code;

/** A machine integer the mapping converts exactly: no bool, no character types. */
template <class T>
concept integer_leaf =
    std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> &&
    !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> && !std::same_as<T, char16_t> &&
    !std::same_as<T, char32_t> && std::same_as<T, std::remove_cv_t<T>> && sizeof(T) <= 8;

/** BSON values without a generic Wire model that map to their own types. */
template <class T>
concept native_leaf = std::same_as<T, bson::object_id> || std::same_as<T, bson::decimal128> ||
                      std::same_as<T, bson::timestamp> || std::same_as<T, bson::utc_datetime>;

/** The element type of a native leaf. */
template <native_leaf T>
inline constexpr element_type native_type = [] {
    if constexpr (std::same_as<T, bson::object_id>) {
        return element_type::object_id;
    } else if constexpr (std::same_as<T, bson::decimal128>) {
        return element_type::decimal128;
    } else if constexpr (std::same_as<T, bson::timestamp>) {
        return element_type::timestamp;
    } else {
        return element_type::datetime;
    }
}();

/** Bind BSON to the shared Wire schema.

    Leaves and their element types:

    | C++ | BSON |
    |---|---|
    | bool | boolean |
    | signed integers of up to 32 bits | int32 |
    | signed 64-bit integers | int64 |
    | unsigned integers of up to 32 bits | int64 (exact) |
    | unsigned 64-bit integers | int64; above the int64 maximum, unsupported_value |
    | double | double |
    | std::string | string (UTF-8, checked both ways) |
    | std::vector<std::byte> | binary of subtype 0x00 |
    | object_id, decimal128, timestamp, utc_datetime | their own types |

    Reading int32 or int64 into any integer type is exact and range checked
    (integer_overflow); nothing converts between integers and doubles, and a
    binary of another subtype is never bytes (type_mismatch). float has no
    BSON width and is excluded at compile time. Records are documents in
    declaration order; dynamic maps have std::string keys (an embedded 0x00
    is embedded_null at run time); sequences are arrays. The shared
    conditions keep the codes of the webcpp.bson category.
*/
struct wire_binding {
    /** The BSON override wins over webcpp::wire::field_name. */
    template <auto Member>
    static constexpr std::string_view override_name = field_name<Member>;

    /** Check the resolved key before any traversal.
        @param name Resolved name of a record member.
        @return True when the name is UTF-8 without an embedded zero.
    */
    static constexpr bool valid_name(std::string_view name) noexcept {
        return !name.contains('\0') && data_formats::detail::valid_utf8_text(name);
    }

    /** Leaves with an exact BSON representation. */
    template <class T>
    static constexpr bool leaf =
        integer_leaf<T> || native_leaf<T> || std::same_as<T, bool> || std::same_as<T, double> ||
        std::same_as<T, std::string> || std::same_as<T, std::vector<std::byte>>;

    /** Element names are text: dynamic maps need std::string keys. */
    template <class K>
    static constexpr bool map_key = std::same_as<K, std::string>;

    /** Translate a shared condition to its webcpp.bson code.
        @param why Shared condition.
        @return A webcpp.bson code, or the webcpp.wire code for conditions BSON lacks.
    */
    static code error(wire::errc why) noexcept {
        switch (why) {
            case wire::errc::type_mismatch: return errc::type_mismatch;
            case wire::errc::integer_overflow: return errc::integer_overflow;
            case wire::errc::missing_field: return errc::missing_field;
            case wire::errc::unknown_field: return errc::unknown_field;
            case wire::errc::duplicate_key: return errc::duplicate_key;
            case wire::errc::sink_rejected: return errc::sink_rejected;
            case wire::errc::unsupported_value: return errc::unsupported_value;
            case wire::errc::invalid_text: return errc::invalid_utf8;
            case wire::errc::invalid_state: return errc::invalid_state;
            case wire::errc::output_limit_exceeded: return errc::document_too_large;
            case wire::errc::incomplete: return errc::incomplete_document;
            default: return wire::make_error_code(why);
        }
    }

    /** Read a native leaf from a native event carrying its exact payload.
        @tparam T object_id, decimal128, timestamp or utc_datetime.
        @param out Destination.
        @param e Generic event.
        @param ec Set to type_mismatch for another event.
        @return complete, or failed with ec set.
    */
    template <native_leaf T>
    static wire::accept accept_leaf(T& out, wire::event const& e, code& ec) noexcept {
        constexpr std::size_t size = [] {
            if constexpr (std::same_as<T, bson::object_id>) {
                return std::size_t{12};
            } else if constexpr (std::same_as<T, bson::decimal128>) {
                return std::size_t{16};
            } else {
                return std::size_t{8};
            }
        }();
        if (e.kind != wire::event_kind::native ||
            e.subtype != static_cast<std::int64_t>(native_type<T>) || e.data.size() != size) {
            ec = make_error_code(errc::type_mismatch);
            return wire::accept::failed;
        }
        if constexpr (std::same_as<T, bson::timestamp>) {
            auto const v = bson::detail::load_le<std::uint64_t>(e.data.data());
            out = {static_cast<std::uint32_t>(v), static_cast<std::uint32_t>(v >> 32U)};
        } else if constexpr (std::same_as<T, bson::utc_datetime>) {
            out.milliseconds =
                static_cast<std::int64_t>(bson::detail::load_le<std::uint64_t>(e.data.data()));
        } else {
            std::memcpy(out.bytes.data(), e.data.data(), size);
        }
        return wire::accept::complete;
    }
};

}  // namespace detail

/** A value with a finite BSON mapping through Wire.
    @tparam T Candidate source type.
*/
template <class T>
concept wire_source = wire::source_for<T, detail::wire_binding>;

/** A value whose whole schema supports checked BSON input through Wire.
    @tparam T Candidate destination type.
*/
template <class T>
concept wire_destination = wire::destination_for<T, detail::wire_binding>;

/** A source that is a whole BSON document: a described record or a dynamic map.

    A BSON root is always a document, so a sequence or a leaf cannot be
    serialized alone; it is refused at compile time.
    @tparam T Candidate source type.
*/
template <class T>
concept document_source = wire_source<T> && (wire::record_for<T, detail::wire_binding> ||
                                             wire::map_for<T, detail::wire_binding>);

/** A destination for a whole BSON document: a described record or a dynamic map.
    @tparam T Candidate destination type.
*/
template <class T>
concept document_destination = wire_destination<T> && (wire::record_for<T, detail::wire_binding> ||
                                                       wire::map_for<T, detail::wire_binding>);

/** The Wire visitor that fills a destination from generic BSON events.

    Drive it with wire::drive over a wire_cursor, or let Codecs drive it
    from the push parser. It stops after the root value is complete.
    @tparam T Destination type.
*/
template <wire_destination T>
using typed_reader = wire::typed_reader<T, detail::wire_binding>;

}  // namespace webcpp::data_formats::bson::adapters

#endif  // WEBCPP_DATA_FORMATS_BSON_ADAPTERS_BINDING_HPP
