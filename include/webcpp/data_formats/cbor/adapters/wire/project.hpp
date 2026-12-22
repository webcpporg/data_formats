// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_PROJECT_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_PROJECT_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/views/container.hpp>
#include <webcpp/data_formats/cbor/views/item.hpp>
#include <webcpp/data_formats/cbor/views/string.hpp>

#include <webcpp/wire/project.hpp>

#include <boost/system/error_code.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::cbor::adapters {

namespace detail {

/** The text of a record key: borrowed when contiguous, joined when chunked.

    A definite text key borrows the input. An indefinite text key is joined
    into owned storage, which is the projection's only allocation for a key.
*/
class key_text {
    std::string_view view_{};
    std::string joined_{};
    bool owned_{};

public:
    /** Borrow contiguous key text.
        @param text Text that outlives this object.
    */
    explicit key_text(std::string_view text) noexcept : view_(text) {}

    /** Own the joined chunks of a key.
        @param text Joined text.
    */
    explicit key_text(std::string&& text) noexcept : joined_(std::move(text)), owned_(true) {}

    /** The complete key text; implicit because the shared projection passes it as a view. */
    operator std::string_view() const noexcept {  // NOLINT(misc-explicit-constructor)
        return owned_ ? std::string_view(joined_) : view_;
    }
};

/** Navigate lazy CBOR item views for the shared projection algorithm.

    Every input path of the binding refuses a tagged item with type_mismatch,
    so a projection and a typed parse of the same input agree.
    @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
struct view_binding : wire_binding {
    /** The node type. */
    using item = views::basic_item_view<Traits>;
    /** The structural kind enumeration of the views. */
    using kind_type = decltype(std::declval<item const&>().type());
    /** Error reporting. */
    using code = boost::system::error_code;

    /** Whether an item has no leading tag. */
    static bool untagged(item const& v) noexcept {
        const auto tags = v.tags();
        return tags.begin() == tags.end();
    }

    /** Visit map entries in wire order; f returns false to stop.

        An untagged text key is checked as UTF-8 before f sees it, so a
        malformed key is invalid_utf8 under both unknown-key policies and for
        every destination, as in typed parsing. The persistent frame holds
        only the iterator and the current entry: each level of a nested
        projection keeps it while its children are projected.
    */
    template <class F>
    static void each_entry(item const& v, F&& f, code& ec) {
        auto entries = first_entry(v, ec);
        if (!entries) {
            return;
        }
        for (auto& it = *entries; it != views::entry_sentinel{}; ++it) {
            auto const entry = *it;
            if (!entry) {
                ec = entry.error().code;
                return;
            }
            if (!f(entry->key, entry->value)) {
                return;
            }
        }
    }

    /** Visit array elements in wire order; f returns false to stop. */
    template <class F>
    static void each_element(item const& v, F&& f, code& ec) {
        auto elements = first_element(v, ec);
        if (!elements) {
            return;
        }
        for (auto& it = *elements; it != views::item_sentinel{}; ++it) {
            auto const element = *it;
            if (!element) {
                ec = element.error().code;
                return;
            }
            if (!f(*element)) {
                return;
            }
        }
    }

    /** The declared element count, an untrusted hint for reservation. */
    static std::optional<std::size_t> element_count(item const& v) {
        auto array = v.as_array();
        if (!array) {
            return std::nullopt;
        }
        auto declared = array->declared_size();
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (!declared || *declared > (std::numeric_limits<std::size_t>::max)()) {
            return std::nullopt;
        }
        return static_cast<std::size_t>(*declared);
    }

    /** A record key must be untagged text; an integer key is never coerced.

        @param key Key item.
        @param ec Set on a malformed text key or chunk.
        @return The key text, or nullopt for another kind.
    */
    static std::optional<key_text> record_key(item const& key, code& ec) {
        if (key.type() != kind_type::text_string || !untagged(key)) {
            return std::nullopt;
        }
        auto text = key.as_text();
        if (!text) {
            ec = text.error().code;
            return std::nullopt;
        }
        if (auto payload = text->contiguous()) {
            return key_text(std::string_view(*payload));
        }
        std::string joined;
        for (auto const chunk : text->chunks()) {
            if (!chunk) {
                ec = chunk.error().code;
                return std::nullopt;
            }
            joined.append(std::string_view(*chunk));
        }
        return key_text(std::move(joined));
    }

    /** Read a dynamic map key. */
    template <class K>
    static void read_key(item const& key, K& out, code& ec) {
        if constexpr (!std::same_as<K, std::string>) {
            // A malformed text key takes precedence over the destination's type.
            if (untagged(key) && key.type() == kind_type::text_string) {
                auto text = key.as_text();
                if (!text) {
                    ec = text.error().code;
                    return;
                }
                for (auto const chunk : text->chunks()) {
                    if (!chunk) {
                        ec = chunk.error().code;
                        return;
                    }
                }
                ec = make_error_code(errc::type_mismatch);
                return;
            }
        }
        read_leaf(key, out, ec);
    }

    /** Read a leaf with an exact conversion. */
    template <class T>
    static void read_leaf(item const& v, T& out, code& ec) {
        if (!untagged(v)) {
            ec = make_error_code(errc::type_mismatch);
        } else if constexpr (std::same_as<T, bool>) {
            assign(v.as_bool(), out, ec);
        } else if constexpr (integer_leaf<T>) {
            read_integer(v, out, ec);
        } else if constexpr (std::same_as<T, std::string> || byte_leaf<T>) {
            read_string(v, out, ec);
        } else {
            static_assert(float_leaf<T>);
            auto bits = v.as_float_bits();
            if (!bits) {
                ec = bits.error().code;
                return;
            }
            ec = read_float(*bits, out);
        }
    }

private:
    // The fallible accessors below run in their own frames, so their results
    // and diagnostics never stay on the stack of a nested projection.

    /** The first entry of an untagged map, or nullopt with ec set. */
    static std::optional<views::basic_entry_iterator<Traits>> first_entry(item const& v, code& ec) {
        if (!untagged(v)) {
            ec = make_error_code(errc::type_mismatch);
            return std::nullopt;
        }
        auto map = v.as_map();
        if (!map) {
            ec = map.error().code;
            return std::nullopt;
        }
        return map->begin();
    }

    /** The first element of an untagged array, or nullopt with ec set. */
    static std::optional<views::basic_item_iterator<Traits>> first_element(item const& v,
                                                                           code& ec) {
        if (!untagged(v)) {
            ec = make_error_code(errc::type_mismatch);
            return std::nullopt;
        }
        auto array = v.as_array();
        if (!array) {
            ec = array.error().code;
            return std::nullopt;
        }
        return array->begin();
    }

    template <class R, class T>
    static void assign(R const& result, T& out, code& ec) {
        if (!result) {
            ec = result.error().code;
        } else {
            out = *result;
        }
    }

    template <class T>
    static void read_integer(item const& v, T& out, code& ec) {
        auto n = v.as_integer();
        if (!n) {
            ec = n.error().code;
            return;
        }
        wire::event e{};
        e.kind = wire::event_kind::integer;
        e.negative = n->negative;
        e.argument = n->argument;
        auto const value = wire::to_integer<T>(e);
        if (!value) {
            ec = make_error_code(errc::number_out_of_range);
            return;
        }
        out = *value;
    }

    /** Append every chunk of a text or byte string to a string or byte vector. */
    template <class T>
    static void read_string(item const& v, T& out, code& ec) {
        auto string = [&] {
            if constexpr (std::same_as<T, std::string>) {
                return v.as_text();
            } else {
                return v.as_bytes();
            }
        }();
        if (!string) {
            ec = string.error().code;
            return;
        }
        out.clear();
        for (auto chunk : string->chunks()) {
            if (!chunk) {
                ec = chunk.error().code;
                return;
            }
            if constexpr (std::same_as<T, std::string>) {
                out.append(*chunk);
            } else {
                auto const part = *chunk;
                auto const* first = reinterpret_cast<std::byte const*>(part.data());
                out.insert(out.end(), first, first + part.size());
            }
        }
    }
};

}  // namespace detail

/** Project a lazily checked item into an application destination.

    The projection navigates the borrowed view: it never reparses, copies the
    document or validates what it does not read. Errors of descendants appear
    when the traversal reaches them, with their CBOR code. Every text key is
    UTF-8 checked when its entry is reached, and the value of an entry skipped
    by wire::unknown_keys::ignore is checked only structurally. Records require
    untagged text keys; an integer key is a type mismatch, never a text key.
    The recursion follows the nesting of T, never the input, and each level
    keeps one view iterator and entry on the stack; the guide gives the
    measured cost on WebAssembly.
    Unknown keys are rejected by default. A failed projection leaves the view
    usable. A sequence or map destination can hold a prefix of complete entries
    after a failure; a record or scalar is assigned only on success.
    @tparam Traits View capacities.
    @tparam T Destination type.
    @param v Item of a live view over stable input.
    @param out Destination disjoint from the input.
    @param ec Cleared on success, else the first failure.
    @param opt Projection policy.
*/
template <class Traits, wire_destination T>
void project(views::basic_item_view<Traits> const& v, T& out, boost::system::error_code& ec,
             wire::project_options opt = {}) {
    wire::project<detail::view_binding<Traits>>(v, out, ec, opt);
}

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_PROJECT_HPP
