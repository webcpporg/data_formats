// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_ADAPTERS_PROJECT_HPP
#define WEBCPP_DATA_FORMATS_BSON_ADAPTERS_PROJECT_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/adapters/binding.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/types.hpp>
#include <webcpp/data_formats/bson/views.hpp>

#include <webcpp/wire/project.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace webcpp::data_formats::bson::adapters {

namespace detail {

/** Navigate BSON views for the shared projection algorithm.

    BSON documents keep their encoded order and may repeat names, so records
    are matched by name: a repeated field is duplicate_key, a repeated map key
    is refused by the destination (sink_rejected). Element counts come from
    the validated index, so a sequence reserves exactly.
*/
struct view_binding : wire_binding {
    /** Counts were checked against the input when the index was built. */
    static constexpr bool validated_counts = true;

    /** The element count of an array, or nothing for another type.
        @param v A value.
        @return The count, or nullopt.
    */
    static std::optional<std::size_t> element_count(views::value_view v) noexcept {
        auto const items = v.as_array();
        return items ? std::optional<std::size_t>(items.unsafe_value().size()) : std::nullopt;
    }

    /** Visit the members of a document in encoded order.
        @param v A value.
        @param f Callback receiving a key and a value; false stops.
        @param ec Set to type_mismatch for another type.
    */
    template <class F>
    static void each_entry(views::value_view v, F&& f, code& ec) {
        auto members = v.as_document();
        if (!members) {
            ec = make_error_code(errc::type_mismatch);
            return;
        }
        for (auto [key, value] : *members) {
            if (!f(key, value)) {
                return;
            }
        }
    }

    /** Visit the elements of an array in order.
        @param v A value.
        @param f Callback receiving a value; false stops.
        @param ec Set to type_mismatch for another type.
    */
    template <class F>
    static void each_element(views::value_view v, F&& f, code& ec) {
        auto items = v.as_array();
        if (!items) {
            ec = make_error_code(errc::type_mismatch);
            return;
        }
        for (auto const item : *items) {
            if (!f(item)) {
                return;
            }
        }
    }

    /** Every element name can name a record field.
        @param key An element name.
        @return The same name.
    */
    static std::optional<std::string_view> record_key(std::string_view key) noexcept { return key; }

    /** Copy a dynamic key.
        @param key An element name.
        @param out Destination.
    */
    static void read_key(std::string_view key, std::string& out, code& /*unused*/) {
        out.assign(key.data(), key.size());
    }

    /** Convert a leaf with the binding's exact rules.
        @tparam T A leaf type.
        @param v A value.
        @param out Destination, assigned on success only.
        @param ec Set to type_mismatch or integer_overflow.
    */
    template <class T>
    static void read_leaf(views::value_view v, T& out, code& ec) {
        auto const take = [&](auto const& r) {
            if (r) {
                out = *r;
            } else {
                ec = r.error();
            }
        };
        if constexpr (std::same_as<T, bool>) {
            take(v.as_bool());
        } else if constexpr (integer_leaf<T>) {
            take(v.to_integer<T>());
        } else if constexpr (std::same_as<T, double>) {
            take(v.as_double());
        } else if constexpr (std::same_as<T, std::string>) {
            auto s = v.as_string();
            if (s) {
                out.assign(s->data(), s->size());
            } else {
                ec = s.error();
            }
        } else if constexpr (std::same_as<T, std::vector<std::byte>>) {
            auto b = v.as_binary();
            if (!b || b->subtype != binary_subtype::generic) {
                ec = make_error_code(errc::type_mismatch);
            } else {
                out.assign(b->data.begin(), b->data.end());
            }
        } else if constexpr (std::same_as<T, bson::object_id>) {
            take(v.as_object_id());
        } else if constexpr (std::same_as<T, bson::decimal128>) {
            take(v.as_decimal128());
        } else if constexpr (std::same_as<T, bson::timestamp>) {
            take(v.as_timestamp());
        } else {
            static_assert(std::same_as<T, bson::utc_datetime>);
            auto ms = v.as_datetime();
            if (ms) {
                out.milliseconds = *ms;
            } else {
                ec = ms.error();
            }
        }
    }
};

}  // namespace detail

/** Project a value of a live view into an application destination.

    The projection only navigates the index: it never reparses or
    re-encodes, and copies only strings, bytes and keys into the
    destination. Records are matched by name in any order and are closed
    (unknown_field, missing_field, duplicate_key; unknown keys may be
    ignored by policy). A sequence or map destination is cleared and
    receives complete entries one at a time, so a failure can leave a
    prefix; a record or a leaf is assigned only after the whole value
    converted. Any value can be projected, not only the root.
    @tparam T A supported leaf, record, sequence or map.
    @param v A value of a live document view, kept disjoint from out.
    @param out Destination.
    @param ec Cleared on success, otherwise the first failure.
    @param options Policy for unknown record keys.
*/
template <wire_destination T>
void project(views::value_view v, T& out, boost::system::error_code& ec,
             wire::project_options options = {}) {
    wire::project<detail::view_binding>(v, out, ec, options);
}

#ifndef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
/** Project a value, throwing boost::system::system_error on failure.
    @tparam T A supported leaf, record, sequence or map.
    @param v A value of a live document view, kept disjoint from out.
    @param out Destination.
    @param options Policy for unknown record keys.
*/
template <wire_destination T>
void project(views::value_view v, T& out, wire::project_options options = {}) {
    boost::system::error_code ec;
    adapters::project(v, out, ec, options);
    if (ec) {
        boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
    }
}
#endif

}  // namespace webcpp::data_formats::bson::adapters

#endif  // WEBCPP_DATA_FORMATS_BSON_ADAPTERS_PROJECT_HPP
