// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VIEWS_STRING_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VIEWS_STRING_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/views/container.hpp>

#include <algorithm>
#include <cassert>
#include <string_view>

namespace webcpp::data_formats::cbor::views {

/** A cached error-aware iterator over definite logical or encoded string chunks.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Text Whether chunks must be valid UTF-8 and expose string_view.
*/
template <class Traits, bool Text>
class basic_chunk_iterator {
public:
    /** Borrowed decoded chunk payload. */
    using payload_type = std::conditional_t<Text, std::string_view, bytes_view>;
    /** Fallible cached dereference type. */
    using result_type = basic_result<payload_type, Traits>;

private:
    /** Independently owned parent descriptor. */
    detail::view_descriptor<Traits> parent_{};
    /** The next encoded chunk header or payload end. */
    std::size_t position_{};
    /** The prepared chunk's payload end. */
    std::size_t next_{};
    /** Concatenated bytes observed so far. */
    std::size_t total_{};
    /** Current encoded chunk position. */
    std::uint64_t index_{};
    /** Work count for this traversal. */
    detail::traversal_state work_{};
    /** Empty is end, while errors remain observable until increment. */
    std::optional<result_type> cached_{};

    /** Preserves ancestor and encoded-chunk positions in failures. */
    [[nodiscard]] basic_diagnostic<Traits> located(basic_diagnostic<Traits> error) const {
        auto prefix = parent_.ancestry;
        if (parent_.value.indefinite) {
            prefix.append({path_kind::string_chunk, index_});
        }
        return detail::prefix_path(error, prefix);
    }

    /** Checks the next complete payload without publishing a provisional text chunk. */
    void payload(detail::header const& value) {
        if (value.argument > parent_.options.max_string_bytes - total_ ||
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            value.argument > (std::numeric_limits<std::size_t>::max)()) {
            cached_.emplace(located(detail::failure<Traits>(errc::size_limit, error_stage::resource,
                                                            value.type_offset, value.start)));
            return;
        }
        const auto length = static_cast<std::size_t>(value.argument);
        if (length > parent_.input.size() - value.payload) {
            cached_.emplace(located(detail::failure<Traits>(
                errc::unexpected_eof, error_stage::syntax, parent_.input.size(), value.start)));
            return;
        }
        next_ = value.payload + length;
        if constexpr (Text) {
            detail::utf8_state utf8;
            const auto checked = utf8.push_span(parent_.input.subspan(value.payload, length));
            if (checked != length || !utf8.complete()) {
                cached_.emplace(located(detail::failure<Traits>(
                    errc::invalid_utf8, error_stage::text, value.payload + checked, value.start)));
                return;
            }
            cached_.emplace(std::string_view(
                reinterpret_cast<char const*>(parent_.input.data() + value.payload), length));
        } else {
            cached_.emplace(parent_.input.subspan(value.payload, length));
        }
        total_ += length;
    }

    /** Prepares one checked chunk, a cached diagnostic or end. */
    void prepare() {
        cached_.reset();
        if (!parent_.value.indefinite) {
            if (index_ == 0) {
                payload(parent_.value);
            }
            return;
        }
        if (position_ < parent_.input.size() && parent_.input[position_] == 0xff) {
            return;
        }
        const auto value =
            detail::read_wire_header<Traits>(parent_.input, position_, parent_.options, work_);
        if (!value) {
            cached_.emplace(located(value.error()));
            return;
        }
        if (value->major != parent_.value.major || value->indefinite) {
            cached_.emplace(located(detail::failure<Traits>(
                errc::invalid_string_chunk, error_stage::syntax, position_, position_)));
            return;
        }
        payload(*value);
    }

public:
    /** Constructs an end/singular iterator. */
    basic_chunk_iterator() = default;

    /** Begins an independent traversal of a recognized string.
     @param parent Owned immutable string descriptor.
    */
    explicit basic_chunk_iterator(detail::view_descriptor<Traits> parent)
        : parent_(parent), position_(parent.value.payload), work_{parent.value.tag_count + 1} {
        prepare();
    }

    /** Returns the prepared validated payload or owned diagnostic.
     @pre This iterator is not at end.
     @return A copy of the cached result.
    */
    [[nodiscard]] result_type operator*() const {
        assert(cached_.has_value());
        // End is exactly the disengaged cache. The iterator precondition
        // above is checked by the assertion unless NDEBUG is defined.
        return *cached_;  // NOLINT(bugprone-unchecked-optional-access)
    }

    /** Advances to another chunk, or consumes the error element.
     @pre This iterator is not at end.
     @return This independent iterator after advancing.
    */
    basic_chunk_iterator& operator++() {
        if (!cached_) {
            return *this;
        }
        if (!*cached_) {
            cached_.reset();
            return *this;
        }
        position_ = next_;
        ++index_;
        prepare();
        return *this;
    }

    /** Advances while retaining an independent prior position.
     @return The old iterator value.
    */
    basic_chunk_iterator operator++(int) {
        auto old = *this;
        ++*this;
        return old;
    }

    /** Compares with a sentinel without reading input.
     @param iterator The traversal position.
     @param sentinel The end marker.
     @return Whether normal end has been reached.
    */
    friend bool operator==(basic_chunk_iterator const& iterator, item_sentinel sentinel) noexcept {
        static_cast<void>(sentinel);
        return !iterator.cached_;
    }
};

/** An independent borrowed range of checked string chunks.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Text Whether the payload is UTF-8 text.
*/
template <class Traits, bool Text>
class basic_chunk_range {
    /** Owned immutable parent descriptor. */
    detail::view_descriptor<Traits> state_;

public:
    /** Binds a recognized string descriptor.
     @param state Immutable string state.
    */
    explicit basic_chunk_range(detail::view_descriptor<Traits> state) : state_(state) {}

    /** Prepares the first checked chunk or a diagnostic.
     @return An independent lazy chunk iterator.
    */
    [[nodiscard]] basic_chunk_iterator<Traits, Text> begin() const {
        return basic_chunk_iterator<Traits, Text>(state_);
    }

    /** Constructs an end marker without reading input.
     @return The end sentinel.
    */
    [[nodiscard]] item_sentinel end() const noexcept { return {}; }
};

/** Borrowed string access with explicit chunking and transactional copying.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Text Whether the string is text or bytes.
*/
template <class Traits, bool Text>
class basic_string_view {
    /** Owned immutable parent descriptor. */
    detail::view_descriptor<Traits> state_;
    /** Typed item access establishes the string kind. */
    friend class basic_item_view<Traits>;

    /** Binds an already recognized string. */
    explicit basic_string_view(detail::view_descriptor<Traits> state) : state_(state) {}

    /** Creates a located content/access failure. */
    [[nodiscard]] basic_diagnostic<Traits> error(errc code, error_stage stage) const {
        return detail::prefix_path(
            detail::failure<Traits>(code, stage, state_.value.type_offset, state_.value.start),
            state_.ancestry);
    }

public:
    /** Borrowed decoded payload type. */
    using payload_type = std::conditional_t<Text, std::string_view, bytes_view>;
    /** Writable output element type. */
    using character_type = std::conditional_t<Text, char, std::uint8_t>;

    /** Accesses a definite payload after checking extent and text validity.
     @return A borrowed payload or an error, including non_contiguous for indefinite form.
    */
    [[nodiscard]] basic_result<payload_type, Traits> contiguous() const {
        if (state_.value.indefinite) {
            return error(errc::non_contiguous, error_stage::conversion);
        }
        return *chunks().begin();
    }

    /** Exposes encoded chunks, including the one logical chunk of a definite string.
     @return An independent range of validated chunk results.
    */
    [[nodiscard]] basic_chunk_range<Traits, Text> chunks() const {
        return basic_chunk_range<Traits, Text>(state_);
    }

    /** Copies concatenated content after a complete validation and capacity preflight.
     @param output Caller-owned nonoverlapping destination storage.
     @pre Output does not overlap the encoded input.
     @return Bytes copied, or a failure with output unchanged.
    */
    [[nodiscard]] basic_result<std::size_t, Traits> copy_to(
        std::span<character_type> output) const {
        if (!state_.value.indefinite) {
            const auto content = contiguous();
            if (!content) {
                return content.error();
            }
            if (content->size() > output.size()) {
                return error(errc::output_too_small, error_stage::output);
            }
            std::copy(content->begin(), content->end(), output.begin());
            return content->size();
        }
        std::size_t total = 0;
        std::uint64_t count = 0;
        for (auto chunk : chunks()) {
            if (!chunk) {
                return chunk.error();
            }
            total += chunk->size();
            ++count;
        }
        if (total > output.size()) {
            return error(errc::output_too_small, error_stage::output);
        }
        // Reserve the second pass's header work before any output is modified.
        const auto root_headers = static_cast<std::uint64_t>(state_.value.tag_count) + 1;
        const auto remaining = state_.options.max_items - root_headers;
        if (count > remaining || count > remaining - count) {
            return error(errc::size_limit, error_stage::resource);
        }
        std::size_t position = 0;
        for (auto chunk : chunks()) {
            // Immutable input and identical options make this pass's checks deterministic.
            if (!chunk) {
                return chunk.error();
            }
            std::copy(chunk->begin(), chunk->end(),
                      output.begin() + static_cast<std::ptrdiff_t>(position));
            position += chunk->size();
        }
        return total;
    }
};

/** Default-capacity text view. */
using text_view = basic_text_view<default_traits>;
/** Default-capacity byte-string view. */
using byte_string_view = basic_byte_string_view<default_traits>;
/** Default-capacity text chunk range. */
using text_chunk_range = basic_chunk_range<default_traits, true>;
/** Default-capacity byte-string chunk range. */
using byte_chunk_range = basic_chunk_range<default_traits, false>;

/** Opens text content without scanning its payload.
 @tparam Traits Fixed storage and diagnostic capacities.
 @return The text descriptor or type_mismatch.
*/
template <class Traits>
inline basic_result<basic_text_view<Traits>, Traits> basic_item_view<Traits>::as_text() const {
    if (type() != kind::text_string) {
        return conversion_error(errc::type_mismatch);
    }
    return basic_text_view<Traits>(state_);
}

/** Opens byte-string content without scanning its payload.
 @tparam Traits Fixed storage and diagnostic capacities.
 @return The byte-string descriptor or type_mismatch.
*/
template <class Traits>
inline basic_result<basic_byte_string_view<Traits>, Traits> basic_item_view<Traits>::as_bytes()
    const {
    if (type() != kind::byte_string) {
        return conversion_error(errc::type_mismatch);
    }
    return basic_byte_string_view<Traits>(state_);
}

}  // namespace webcpp::data_formats::cbor::views

#endif  // WEBCPP_DATA_FORMATS_CBOR_VIEWS_STRING_HPP
