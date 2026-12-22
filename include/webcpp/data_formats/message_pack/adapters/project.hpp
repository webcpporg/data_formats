// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_PROJECT_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_PROJECT_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/adapters/binding.hpp>
#include <webcpp/data_formats/message_pack/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>
#include <webcpp/data_formats/message_pack/views.hpp>

#include <webcpp/wire/project.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <concepts>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace webcpp::data_formats::message_pack::adapters {

namespace detail {

/** Navigate MessagePack views for the shared projection algorithm.

    Views are validated when they are built, so every count is exact and
    no descendant can fail lazily: the only failures are those of the
    destination. A record key must be a str; a key of another kind never
    names a field. A count is checked against the input bytes, one byte
    per element at least, not against the size of a destination element,
    so the binding leaves Wire's cap on reservations in place: a sequence
    reserves at most 1 MiB of elements before its first element converts.
    @tparam Text How std::string treats the bytes of a str.
*/
template <text_policy Text>
struct view_binding : basic_binding<Text> {
    /** Visit the pairs of a map in wire order; f returns false to stop. */
    template <class F>
    static void each_entry(views::value_view v, F&& f, boost::system::error_code& ec) {
        auto const map = v.as_map();
        if (!map) {
            ec = map.error();
            return;
        }
        for (auto [key, value] : *map) {
            if (!f(key, value)) {
                return;
            }
        }
    }

    /** Visit the elements of an array in order; f returns false to stop. */
    template <class F>
    static void each_element(views::value_view v, F&& f, boost::system::error_code& ec) {
        auto const array = v.as_array();
        if (!array) {
            ec = array.error();
            return;
        }
        for (auto const element : *array) {
            if (!f(element)) {
                return;
            }
        }
    }

    /** The exact element count of an array, or nothing for another kind. */
    static std::optional<std::size_t> element_count(views::value_view v) noexcept {
        if (!v.is_array()) {
            return std::nullopt;
        }
        return v.size();
    }

    /** Borrow a record key and preserve any validation error from the view. */
    static std::optional<std::string_view> record_key(views::value_view key,
                                                      boost::system::error_code& ec) {
        auto const name = Text == text_policy::utf8 ? key.as_utf8() : key.as_str();
        if (!name) {
            ec = name.error();
            return std::nullopt;
        }
        return *name;
    }

    /** Read a dynamic map key. */
    template <class K>
    static void read_key(views::value_view key, K& out, boost::system::error_code& ec) {
        read_leaf(key, out, ec);
    }

    /** Read a leaf with an exact conversion. */
    template <class T>
    static void read_leaf(views::value_view v, T& out, boost::system::error_code& ec) {
        if constexpr (std::same_as<T, bool>) {
            assign(v.as_bool(), out, ec);
        } else if constexpr (integer_leaf<T>) {
            assign(v.template as_integer<T>(), out, ec);
        } else if constexpr (float_leaf<T>) {
            auto const bits = v.as_float_bits();
            if (!bits) {
                ec = bits.error();
                return;
            }
            ec = read_float(*bits, out);
        } else if constexpr (std::same_as<T, std::string>) {
            auto const text = Text == text_policy::utf8 ? v.as_utf8() : v.as_str();
            if (!text) {
                ec = text.error();
                return;
            }
            out.assign(text->data(), text->size());
        } else if constexpr (std::same_as<T, std::vector<std::byte>>) {
            auto const bytes = v.as_bin();
            if (!bytes) {
                ec = bytes.error();
                return;
            }
            out.assign(bytes->begin(), bytes->end());
        } else {
            static_assert(std::same_as<T, message_pack::timestamp>);
            assign(v.as_timestamp(), out, ec);
        }
    }

private:
    template <class R, class T>
    static void assign(R const& r, T& out, boost::system::error_code& ec) {
        if (!r) {
            ec = r.error();
        } else {
            out = *r;
        }
    }
};

}  // namespace detail

/** Project a value of a validated document into an application destination.

    The projection only navigates the index: it never reparses, copies the
    document or re-encodes. A sequence destination reserves at most 1 MiB
    of elements ahead of conversion and grows as elements complete, so a
    small document cannot force a large allocation. Records are closed by
    default (unknown_field, missing_field, duplicate_key) unless the mapping
    ignores unknown keys; a record key must be a str. A std::string must
    hold well-formed UTF-8 (invalid_utf8) unless Text is
    text_policy::opaque, under which record names may be any bytes too.
    Integers are range checked, floats keep their bits, a str never
    initializes a byte vector nor a bin a string, and a timestamp is the
    type -1 extension. A sequence or map destination can hold a prefix of
    complete entries after a failure; a record or scalar is assigned only on
    success. The result borrows nothing from the input. Under the utf8
    policy a record name of T that is not well-formed UTF-8 is a
    compile-time error.
    @tparam Text How std::string treats the bytes of a str.
    @tparam T Destination type.
    @param v A value of a live document, kept stable and disjoint from out.
    @param out Destination.
    @param ec Cleared on success, else the first failure.
    @param mapping Policy for record keys the destination does not describe.
*/
template <text_policy Text = text_policy::utf8, wire_destination<Text> T>
void project(views::value_view v, T& out, boost::system::error_code& ec,
             wire::project_options mapping = {}) {
    wire::project<detail::view_binding<Text>>(v, out, ec, mapping);
}

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
/** Project a value and raise boost::system::system_error on failure.
    @tparam Text How std::string treats the bytes of a str.
    @tparam T Destination type.
    @param v A value of a live document, kept stable and disjoint from out.
    @param out Destination.
    @param mapping Policy for record keys the destination does not describe.
*/
template <text_policy Text = text_policy::utf8, wire_destination<Text> T>
void project(views::value_view v, T& out, wire::project_options mapping = {}) {
    boost::system::error_code ec;
    adapters::project<Text>(v, out, ec, mapping);
    if (ec) {
        boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
    }
}
#endif

}  // namespace webcpp::data_formats::message_pack::adapters

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_ADAPTERS_PROJECT_HPP
