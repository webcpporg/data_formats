// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_PROJECT_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_PROJECT_HPP
#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/adapters/record.hpp>

#include <webcpp/data_formats/bencode/views.hpp>
#include <webcpp/wire/project.hpp>

#include <concepts>
#include <cstddef>
#include <ranges>
#include <string>
#include <system_error>
#include <utility>

namespace webcpp::data_formats::bencode::adapters {
namespace detail {
/** Navigate strict Bencode views for the shared projection algorithm. */
struct view_binding : wire_binding {
    /** Strict views hold unique keys in unsigned byte order. */
    static constexpr std::optional<wire::key_order> canonical_record_order =
        wire::key_order::bytewise;

    /** Count the pairs of a dictionary, or nothing for another kind. */
    static std::optional<std::size_t> entry_count(views::value_view v) noexcept {
        auto const obj = v.try_as_object();
        return obj ? std::optional<std::size_t>(obj.unsafe_value().size()) : std::nullopt;
    }

    /** Count the elements of a list, or nothing for another kind. */
    static std::optional<std::size_t> element_count(views::value_view v) noexcept {
        auto const items = v.try_as_array();
        return items ? std::optional<std::size_t>(items.unsafe_value().size()) : std::nullopt;
    }

    /** Visit the pairs of a dictionary in wire order. */
    template <class F>
    static void each_entry(views::value_view v, F&& f, code& ec) {
        auto obj = v.try_as_object();
        if (!obj) {
            ec = errc::type_mismatch;
            return;
        }
        for (auto [key, field] : *obj) {
            if (!f(key, field)) {
                return;
            }
        }
    }

    /** Visit the elements of a list in order. */
    template <class F>
    static void each_element(views::value_view v, F&& f, code& ec) {
        auto items = v.try_as_array();
        if (!items) {
            ec = errc::type_mismatch;
            return;
        }
        for (auto const item : *items) {
            if (!f(item)) {
                return;
            }
        }
    }

    /** Every binary key can name a record field. */
    static std::optional<std::string_view> record_key(byte_view key) noexcept {
        return as_text(key);
    }

    /** Copy a dynamic key. */
    static void read_key(byte_view key, std::string& out, code& /*ec*/) {
        out = std::string(as_text(key));
    }

    /** Convert an integer with a range check, or copy an octet string. */
    template <class T>
    static void read_leaf(views::value_view v, T& out, code& ec) {
        if constexpr (number<T>) {
            auto n = v.try_to_number<T>();
            if (!n) {
                ec = n.error();
            } else {
                out = *n;
            }
        } else {
            auto bytes = v.try_as_byte_string();
            if (!bytes) {
                ec = errc::type_mismatch;
            } else {
                out = as_text(*bytes);
            }
        }
    }
};

/** Fill a private value or append complete entries to a root collection. */
template <destination T>
void project_node(views::value_view v, T& out, code& ec) {
    wire::detail::project_node<view_binding>(v, out, wire::project_options(), ec);
}
}  // namespace detail

/** Project an indexed subtree without reparsing it.

    The document and its input remain stable and disjoint from out. Each
    string and map key is copied. Integer conversions check the target range.
    Record fields must match the complete set of configured wire names.
    Noncanonical input is rejected before modifying out. A sequence or map
    is cleared and can retain a prefix of complete entries on failure. A
    record or scalar is assigned only after successful conversion. Allocator
    and application exceptions propagate. The result borrows no input bytes.
    @tparam T Supported scalar, described record, writable sequence or map.
    @param v A subtree of a live indexed document.
    @param out Destination kept disjoint from the document and its bytes.
    @param ec Cleared on success, otherwise set to the conversion error.
*/
template <detail::destination T>
void project(views::value_view v, T& out, boost::system::error_code& ec) {
    ec.clear();
    if (!v.is_canonical()) {
        ec = errc::non_canonical_encoding;
        return;
    }
    wire::project<detail::view_binding>(v, out, ec);
}

/** Translate a projection failure to a standard error code.
    @tparam T Supported scalar, described record, writable sequence or map.
    @param v A subtree of a live indexed document.
    @param out Destination kept disjoint from the document and its bytes.
    @param ec Cleared on success, otherwise set to the conversion error.
*/
template <detail::destination T>
void project(views::value_view v, T& out, std::error_code& ec) {
    boost::system::error_code tmp;
    adapters::project(v, out, tmp);
    ec = tmp;
}

#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
/** Project a typed value and raise any reported failure.
    @tparam T Supported scalar, described record, writable sequence or map.
    @param v A subtree of a live indexed document.
    @param out Destination kept disjoint from the document and its bytes.
    @par Exceptions
    Throws `boost::system::system_error` on a reported projection failure.
*/
template <detail::destination T>
void project(views::value_view v, T& out) {
    boost::system::error_code ec;
    adapters::project(v, out, ec);
    if (ec) {
        boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
    }
}
#endif
}  // namespace webcpp::data_formats::bencode::adapters
#endif
