// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PROJECT_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PROJECT_HPP

#include <webcpp/data_formats/ubjson/config.hpp>

#include <webcpp/data_formats/ubjson/adapters/binding.hpp>
#include <webcpp/data_formats/ubjson/error.hpp>
#include <webcpp/data_formats/ubjson/types.hpp>
#include <webcpp/data_formats/ubjson/views.hpp>

#include <webcpp/wire/project.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace webcpp::data_formats::ubjson::adapters {

namespace detail {

/** Navigate UBJSON views for the shared projection algorithm.

    It accepts exactly what typed input accepts. Keys are matched by lookup,
    because UBJSON fixes no key order and does not forbid repeated keys;
    a repeated record key is duplicate_key. A counted array's size is a
    reservation hint only, capped by Wire, because an optimized array of
    null or boolean values declares elements without payload bytes.
*/
struct view_binding : wire_binding {
    /** Visit the pairs of an object in input order; f returns false to stop.
        @param v Value.
        @param f Callback taking the key and the value.
        @param ec Set to type_mismatch for another kind.
    */
    template <class F>
    static void each_entry(views::value_view v, F&& f, code& ec) {
        auto members = v.as_object();
        if (!members) {
            ec = members.error();
            return;
        }
        for (auto [key, value] : *members) {
            if (!f(key, value)) {
                return;
            }
        }
    }

    /** Visit the elements of an array in order; f returns false to stop.
        @param v Value.
        @param f Callback taking the element.
        @param ec Set to type_mismatch for another kind.
    */
    template <class F>
    static void each_element(views::value_view v, F&& f, code& ec) {
        auto items = v.as_array();
        if (!items) {
            ec = items.error();
            return;
        }
        for (auto const item : *items) {
            if (!f(item)) {
                return;
            }
        }
    }

    /** The element count of an array, a hint for reservation.
        @param v Value.
        @return The count, or nothing for another kind.
    */
    static std::optional<std::size_t> element_count(views::value_view v) noexcept {
        auto items = v.as_array();
        return items ? std::optional<std::size_t>(items.unsafe_value().size()) : std::nullopt;
    }

    /** Every UBJSON key is validated UTF-8 text that can name a field.
        @param key Key text borrowed from the input.
        @return The key.
    */
    static std::optional<std::string_view> record_key(std::string_view key) noexcept { return key; }

    /** Copy a dynamic key.
        @param key Key text borrowed from the input.
        @param out Destination key.
    */
    static void read_key(std::string_view key, std::string& out, code& /*ec*/) { out.assign(key); }

    /** Convert a leaf exactly, as typed input does.
        @tparam T A leaf of wire_binding.
        @param v Value.
        @param out Assigned on success.
        @param ec Set on failure.
    */
    template <class T>
    static void read_leaf(views::value_view v, T& out, code& ec) {
        if constexpr (std::same_as<T, bool>) {
            assign(v.as_bool(), out, ec);
        } else if constexpr (std::same_as<T, std::byte>) {
            auto const n = v.as_integer<std::uint8_t>();
            if (!n) {
                ec = n.error();
            } else {
                out = static_cast<std::byte>(*n);
            }
        } else if constexpr (integer_leaf<T>) {
            assign(v.as_integer<T>(), out, ec);
        } else if constexpr (std::same_as<T, float>) {
            assign(v.as_float(), out, ec);
        } else if constexpr (std::same_as<T, double>) {
            assign(v.as_double(), out, ec);
        } else if constexpr (std::same_as<T, std::string>) {
            auto const text = v.as_string();
            if (!text) {
                ec = text.error();
            } else {
                out.assign(*text);
            }
        } else {
            static_assert(binary_leaf<T>);
            read_binary(v, out, ec);
        }
    }

private:
    template <class R, class T>
    static void assign(R const& result, T& out, code& ec) {
        if (!result) {
            ec = result.error();
        } else {
            out = *result;
        }
    }

    /** Copy an optimized uint8 array at once, or check every element of another array. */
    static void read_binary(views::value_view v, std::vector<std::byte>& out, code& ec) {
        if (auto const bytes = v.as_binary()) {
            out.assign(bytes->begin(), bytes->end());
            return;
        }
        auto const items = v.as_array();
        if (!items) {
            ec = items.error();
            return;
        }
        out.clear();
        // An optimized array of null or boolean values declares elements
        // without payload bytes: its count is only a hint.
        out.reserve((std::min)(items->size(), std::size_t{1} << 20U));
        for (auto const item : *items) {
            auto const n = item.as_integer<std::uint8_t>();
            if (!n) {
                ec = n.error();
                return;
            }
            out.push_back(static_cast<std::byte>(*n));
        }
    }
};

/** A destination that view projection can fill.
    @tparam T Candidate destination type.
*/
template <class T>
concept view_destination = wire::destination_for<T, view_binding>;

}  // namespace detail

/** Project an indexed value into an application destination without reparsing.

    The projection navigates the borrowed index and converts exactly as
    the typed reader does, with the same errors for the same value. Strings and
    keys are copied; the result borrows no input. A sequence or map
    destination is cleared and can hold a prefix of complete entries after a
    failure; a record or scalar is assigned only on success. The document,
    its input and its index storage must stay alive and unchanged during the
    call and be disjoint from out.
    @tparam T Destination type.
    @param v A value of a live document.
    @param out Destination.
    @param ec Cleared on success, otherwise the first failure.
    @param options Policy for unknown record keys.
*/
template <destination T>
    requires detail::view_destination<T>
void project(views::value_view v, T& out, boost::system::error_code& ec,
             wire::project_options options = {}) {
    wire::project<detail::view_binding>(v, out, ec, options);
}

#ifndef WEBCPP_DATA_FORMATS_UBJSON_NO_EXCEPTIONS
/** Project an indexed value, throwing boost::system::system_error on failure.
    @tparam T Destination type.
    @param v A value of a live document.
    @param out Destination.
    @param options Policy for unknown record keys.
*/
template <destination T>
    requires detail::view_destination<T>
void project(views::value_view v, T& out, wire::project_options options = {}) {
    boost::system::error_code ec;
    adapters::project(v, out, ec, options);
    if (ec) {
        boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
    }
}
#endif

}  // namespace webcpp::data_formats::ubjson::adapters

#endif  // WEBCPP_DATA_FORMATS_UBJSON_ADAPTERS_PROJECT_HPP
