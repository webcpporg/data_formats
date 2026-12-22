// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_VIEWS_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_VIEWS_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>
#include <webcpp/data_formats/bencode/validate.hpp>
#include <webcpp/data_formats/bencode/views/container.hpp>
#include <webcpp/data_formats/bencode/views/index.hpp>
#include <webcpp/data_formats/bencode/views/value.hpp>

namespace webcpp::data_formats::bencode::views {

namespace detail {
struct field_selector;
}  // namespace detail

/** One complete encoded field borrowed directly from a strict document.

    The caller keeps the input alive and unchanged. No index or parser workspace
    is needed after the lookup completes.
*/
class encoded_view {
    friend struct detail::field_selector;
    byte_view bytes_;
    std::size_t begin_;

    encoded_view(byte_view bytes, std::size_t begin) noexcept : bytes_(bytes), begin_(begin) {}

public:
    /** Return the original value, excluding the object key.
     @return Borrowed bytes including the length prefix or delimiters.
    */
    [[nodiscard]] byte_view encoded_bytes() const noexcept { return bytes_; }

    /** Locate the encoded field in its original document.
     @return Half-open byte interval relative to the input.
    */
    [[nodiscard]] bencode::source_range source_range() const noexcept {
        return {.begin = {begin_}, .end = {begin_ + bytes_.size()}};
    }
};

namespace detail {

/** Retain only the selected field's boundaries while validating the full input. */
struct field_selector {
    /** Requested key borrowed for the duration of the lookup. */
    byte_view wanted;
    /** Number of open containers including the root. */
    std::size_t depth{};
    /** Start of the selected value, or zero while looking for the key. */
    std::size_t begin{};
    /** Exclusive end of the selected value, or zero before completion. */
    std::size_t end{};

    /** Observe keys at the root and count open containers. */
    errc open(event const& e, kind type) noexcept {
        if (type == kind::object || type == kind::array) {
            ++depth;
        } else if (e.type == event_kind::key && depth == 1 && begin == 0 &&
                   std::ranges::equal(e.data, wanted)) {
            // The first byte after a key starts its value. Zero is never a legal
            // field offset, even for the empty key.
            begin = e.end;
        }
        return errc::success;
    }

    /** Retain only the end of the selected value. */
    void close(event const& e) noexcept {
        if (e.type == event_kind::dictionary_end || e.type == event_kind::array_end) {
            --depth;
        }
        if (depth == 1 && e.begin == begin) {
            end = e.end;
        }
    }

    /** Publish the borrowed span only after complete validation succeeds. */
    result<encoded_view> find(byte_view input, limits bounds,
                              std::optional<parser_workspace> work) {
        auto status =
            bencode::detail::read_index(*this, input, parse_options{.limits = bounds}, work);
        if (!status) {
            return status.error();
        }
        if (status->status != parse_status::item_complete || status->consumed != input.size() ||
            depth != 0 || input.empty()) {
            return fail(errc::invalid_state, status->consumed, stage::index);
        }
        if (input.front() != std::byte{'d'}) {
            return fail(errc::type_mismatch, 0, stage::index);
        }
        if (end == 0) {
            return fail(errc::key_not_found, 0, stage::index);
        }
        return encoded_view(input.subspan(begin, end - begin), begin);
    }
};

}  // namespace detail

/** Find one top-level field without allocating a document index.

    Validates the whole strict document, including all bytes after the field.
    Uses one parser frame per open container and no dynamic storage.
    @tparam R Stable, contiguous range of bytes.
    @param input Complete document kept alive and unchanged by the caller.
    @param key Exact object key bytes, borrowed for this call.
    @param bounds Logical budgets applied to the complete input.
    @param work Optional frames disjoint from input and key, otherwise 64 local frames.
    @return Borrowed encoded field, a parse diagnostic, type_mismatch for a
    non-object root or key_not_found for an absent key.
*/
template <stable_byte_range R>
[[nodiscard]] result<encoded_view> find_view(R&& input, byte_view key, limits bounds = limits(),
                                             std::optional<parser_workspace> work = {}) {
    return detail::field_selector{.wanted = key}.find(byte_view{input}, bounds, work);
}

/** Find one field by a sized character key, preserving embedded zeroes.
    @tparam R Stable, contiguous range of bytes.
    @param input Complete strict document kept alive and unchanged by the caller.
    @param key Key viewed as bytes without character conversion.
    @param bounds Logical budgets applied to the complete input.
    @param work Optional frames disjoint from input and key, otherwise 64 local frames.
    @return Borrowed encoded field or a diagnostic.
*/
template <stable_byte_range R>
[[nodiscard]] result<encoded_view> find_view(R&& input, std::string_view key,
                                             limits bounds = limits(),
                                             std::optional<parser_workspace> work = {}) {
    return find_view(input, as_bytes(key), bounds, work);
}

/** Find one field by a character array, excluding only a final terminator.
    @tparam R Stable, contiguous range of bytes.
    @tparam N Number of characters including any terminator.
    @param input Complete strict document kept alive and unchanged by the caller.
    @param key Object key, borrowed for this call.
    @param bounds Logical budgets applied to the complete input.
    @param work Optional frames disjoint from input and key, otherwise 64 local frames.
    @return Borrowed encoded field or a diagnostic.
*/
template <stable_byte_range R, std::size_t N>
// NOLINTNEXTLINE(modernize-avoid-c-arrays): a string literal keeps its length in its type
[[nodiscard]] result<encoded_view> find_view(R&& input, char const (&key)[N],
                                             limits bounds = limits(),
                                             std::optional<parser_workspace> work = {}) {
    return find_view(input, as_bytes(key), bounds, work);
}

}  // namespace webcpp::data_formats::bencode::views

#endif  // WEBCPP_DATA_FORMATS_BENCODE_VIEWS_HPP
