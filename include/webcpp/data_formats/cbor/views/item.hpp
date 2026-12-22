// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VIEWS_ITEM_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VIEWS_ITEM_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/numeric.hpp>
#include <webcpp/data_formats/cbor/detail/scanner.hpp>

#include <iterator>
#include <ranges>
#include <type_traits>

namespace webcpp::data_formats::cbor::detail {

/** Immutable value descriptor with an owned bounded ancestor path. */
template <class Traits>
struct view_descriptor {
    /** Original immutable input. */
    bytes_view input{};
    /** Already recognized tagged header. */
    header value{};
    /** Inherited runtime limits. */
    read_options options{};
    /** Open ancestor-container count. */
    std::size_t depth{};
    /** Owned ancestor positions, without a failure code. */
    basic_diagnostic<Traits> ancestry{};
};

/** Prefixes local diagnostics without losing a previously truncated root-most path. */
template <class Traits>
inline basic_diagnostic<Traits> prefix_path(basic_diagnostic<Traits> error,
                                            basic_diagnostic<Traits> const& prefix) {
    auto result = error;
    result.path_size = 0;
    result.path_truncated = prefix.path_truncated || error.path_truncated;
    for (std::size_t i = 0; i < prefix.path_size; ++i) {
        result.append(prefix.path[i]);
    }
    for (std::size_t i = 0; i < error.path_size; ++i) {
        result.append(error.path[i]);
    }
    return result;
}

/** Central private construction/access bridge for immutable view descriptors. */
struct view_access;

}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor::views {

/** A borrowed array descriptor.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_array_view;
/** A borrowed map descriptor.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_map_view;
/** A borrowed text or byte-string descriptor.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Text Whether content is UTF-8 text.
*/
template <class Traits, bool Text>
class basic_string_view;
/** A text descriptor preserving the selected traits.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
using basic_text_view = basic_string_view<Traits, true>;
/** A byte-string descriptor preserving the selected traits.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
using basic_byte_string_view = basic_string_view<Traits, false>;

/** A borrowed leading-tag range whose headers were already recognized. */
class tag_range {
    /** Original input. */
    bytes_view input_{};
    /** Initial tag position. */
    std::size_t begin_{};
    /** Untagged header position. */
    std::size_t end_{};

public:
    /** A forward iterator over bounded-size, validated tag headers. */
    class iterator {
        /** Original input. */
        bytes_view input_{};
        /** Current tag or end position. */
        std::size_t position_{};

    public:
        /** The standard iterator traversal category. */
        using iterator_category = std::forward_iterator_tag;
        /** The standard iterator concept. */
        using iterator_concept = std::forward_iterator_tag;
        /** An exact tag number. */
        using value_type = std::uint64_t;
        /** A signed iterator difference. */
        using difference_type = std::ptrdiff_t;
        /** A by-value tag reference. */
        using reference = value_type;

        /** Constructs a singular iterator. */
        iterator() = default;

        /** Binds a recognized tag position.
         @param input Original immutable bytes.
         @param position A recognized tag or end position.
        */
        iterator(bytes_view input, std::size_t position) : input_(input), position_(position) {}

        /** Reads the already recognized tag argument.
         @return The exact unsigned tag number.
        */
        value_type operator*() const noexcept {
            const auto additional = input_[position_] & 0x1fU;
            if (additional < 24) {
                return additional;
            }
            const std::size_t count = std::size_t{1} << (additional - 24U);
            std::uint64_t value = 0;
            for (std::size_t i = 0; i < count; ++i) {
                value = (value << 8U) | input_[position_ + 1 + i];
            }
            return value;
        }

        /** Advances over one constant-size tag header.
         @return This iterator after advancing.
        */
        iterator& operator++() noexcept {
            const auto additional = input_[position_] & 0x1fU;
            position_ += 1 + (additional < 24 ? 0 : std::size_t{1} << (additional - 24U));
            return *this;
        }

        /** Advances while preserving an independent previous position.
         @return The old iterator value.
        */
        iterator operator++(int) noexcept {
            auto old = *this;
            ++*this;
            return old;
        }

        /** Compares positions in the same backing input.
         @param left The first iterator.
         @param right The second iterator.
         @return Whether both refer to the same position.
        */
        friend bool operator==(iterator const& left, iterator const& right) noexcept {
            return left.input_.data() == right.input_.data() && left.position_ == right.position_;
        }
    };

    /** Constructs an empty range. */
    tag_range() = default;

    /** Binds the known complete leading-tag extent.
     @param input Original immutable bytes.
     @param begin Initial tag offset.
     @param end Untagged header offset.
    */
    tag_range(bytes_view input, std::size_t begin, std::size_t end)
        : input_(input), begin_(begin), end_(end) {}

    /** Returns the first recognized tag.
     @return A bounded constant-time tag iterator.
    */
    [[nodiscard]] iterator begin() const noexcept { return {input_, begin_}; }

    /** Returns the position after the final tag.
     @return The common end iterator.
    */
    [[nodiscard]] iterator end() const noexcept { return {input_, end_}; }
};

/** A lazy borrowed CBOR item with independent immutable descriptor state.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_item_view {
    /** Owned descriptor; payload alone is borrowed. */
    detail::view_descriptor<Traits> state_;
    /** Only view factories can assert a recognized header. */
    friend struct detail::view_access;

    /** Constructs a recognized immutable descriptor. */
    explicit basic_item_view(detail::view_descriptor<Traits> state) : state_(state) {}

    /** Creates a conversion error with the complete inherited root-most path. */
    [[nodiscard]] basic_diagnostic<Traits> conversion_error(errc code) const {
        return detail::prefix_path(
            detail::failure<Traits>(code, error_stage::conversion, state_.value.type_offset,
                                    state_.value.start),
            state_.ancestry);
    }

public:
    /** Returns the untagged structural kind.
     @return The recognized kind without validating descendants.
    */
    [[nodiscard]] kind type() const noexcept { return state_.value.type; }

    /** Returns the tagged item's physical starting offset.
     @return A zero-based offset in the original input.
    */
    [[nodiscard]] std::size_t offset() const noexcept { return state_.value.start; }

    /** Exposes every leading tag without interpreting its meaning.
     @return A borrowed range in encoded order.
    */
    [[nodiscard]] tag_range tags() const noexcept {
        return {state_.input, state_.value.start, state_.value.type_offset};
    }

    /** Returns the full-width native CBOR integer.
     @return The exact sign/argument pair or type_mismatch.
    */
    [[nodiscard]] basic_result<integer, Traits> as_integer() const {
        if (type() != kind::unsigned_integer && type() != kind::negative_integer) {
            return conversion_error(errc::type_mismatch);
        }
        return integer{type() == kind::negative_integer, state_.value.argument};
    }

    /** Converts an integer exactly to a signed sixty-four-bit value.
     @return The exact integer, a type error or number_out_of_range.
    */
    [[nodiscard]] basic_result<std::int64_t, Traits> as_int64() const {
        const auto value = as_integer();
        if (!value) {
            return value.error();
        }
        if (value->argument >
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
            return conversion_error(errc::number_out_of_range);
        }
        const auto magnitude = static_cast<std::int64_t>(value->argument);
        return value->negative ? -1 - magnitude : magnitude;
    }

    /** Converts an integer exactly to an unsigned sixty-four-bit value.
     @return The nonnegative argument, a type error or number_out_of_range.
    */
    [[nodiscard]] basic_result<std::uint64_t, Traits> as_uint64() const {
        const auto value = as_integer();
        if (!value) {
            return value.error();
        }
        if (value->negative) {
            return conversion_error(errc::number_out_of_range);
        }
        return value->argument;
    }

    /** Returns raw IEEE bits without loading signaling NaNs.
     @return The original width and payload, or type_mismatch.
    */
    [[nodiscard]] basic_result<float_bits, Traits> as_float_bits() const {
        if (type() != kind::floating_point) {
            return conversion_error(errc::type_mismatch);
        }
        return state_.value.floating();
    }

    /** Converts a floating value to double without accepting integer kinds.
     @return The widened floating value or type_mismatch.
    */
    [[nodiscard]] basic_result<double, Traits> as_double() const {
        const auto value = as_float_bits();
        if (!value) {
            return value.error();
        }
        return detail::as_double(*value);
    }

    /** Reads a boolean without coercion.
     @return The boolean or type_mismatch.
    */
    [[nodiscard]] basic_result<bool, Traits> as_bool() const {
        if (type() != kind::boolean) {
            return conversion_error(errc::type_mismatch);
        }
        return state_.value.argument == 21;
    }

    /** Reads an unassigned legal simple value.
     @return Its code, or type_mismatch for booleans, null, undefined and other kinds.
    */
    [[nodiscard]] basic_result<std::uint8_t, Traits> as_simple() const {
        if (type() != kind::simple) {
            return conversion_error(errc::type_mismatch);
        }
        return static_cast<std::uint8_t>(state_.value.argument);
    }

    /** Opens an array without scanning its children.
     @return A borrowed array or type_mismatch.
    */
    [[nodiscard]] basic_result<basic_array_view<Traits>, Traits> as_array() const;

    /** Opens a map without scanning its entries.
     @return A borrowed map or type_mismatch.
    */
    [[nodiscard]] basic_result<basic_map_view<Traits>, Traits> as_map() const;

    /** Opens text without scanning its payload.
     @return A borrowed text view or type_mismatch.
    */
    [[nodiscard]] basic_result<basic_text_view<Traits>, Traits> as_text() const;

    /** Opens bytes without scanning their payload.
     @return A borrowed byte-string view or type_mismatch.
    */
    [[nodiscard]] basic_result<basic_byte_string_view<Traits>, Traits> as_bytes() const;

    /** Finds the exact encoded extent without requiring UTF-8 or tag semantics.
     @return Borrowed original bytes including leading tags, or a located structural failure.
    */
    [[nodiscard]] basic_result<bytes_view, Traits> encoded_bytes() const {
        detail::traversal_state work{};
        const auto end = detail::scan_item<Traits>(state_.input, state_.value.start, state_.options,
                                                   work, state_.depth, {.utf8 = false});
        if (!end) {
            return detail::prefix_path(end.error(), state_.ancestry);
        }
        return state_.input.subspan(state_.value.start, *end - state_.value.start);
    }

    /** Validates this item independently of any trailing document bytes.
     @param options Additional selected checks.
     @return Success or the first owned diagnostic encountered.
    */
    [[nodiscard]] basic_result<void, Traits> validate(validation_options options = {}) const {
        detail::traversal_state work{};
        const auto end = detail::scan_item<Traits>(state_.input, state_.value.start, state_.options,
                                                   work, state_.depth, options);
        if (!end) {
            return detail::prefix_path(end.error(), state_.ancestry);
        }
        return {};
    }
};

/** A fully scanned item with a known immutable encoded extent.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_validated_item_view : public basic_item_view<Traits> {
    /** Known original extent. */
    bytes_view encoded_{};
    /** Checks completed when this descriptor was constructed. */
    validation_options checks_{};
    /** Only successful checked factories construct this type. */
    friend struct detail::view_access;

    /** Records a validated extent and the checks that established it. */
    basic_validated_item_view(basic_item_view<Traits> item, bytes_view encoded,
                              validation_options checks)
        : basic_item_view<Traits>(item), encoded_(encoded), checks_(checks) {}

public:
    /** Returns the already checked encoded extent in constant time.
     @return Original bytes including leading tags.
    */
    [[nodiscard]] bytes_view encoded_bytes() const noexcept { return encoded_; }

    /** Reports the checks completed when the view was built.
     @return The selected validation policy.
    */
    [[nodiscard]] validation_options checks() const noexcept { return checks_; }
};

/** A lazy single-root document descriptor over immutable borrowed bytes.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Traits>
class basic_document_view {
    /** The recognized root, without an eager descendant scan. */
    basic_item_view<Traits> root_;
    /** Factories establish the recognized root invariant. */
    friend struct detail::view_access;

    /** Binds the recognized root. */
    explicit basic_document_view(basic_item_view<Traits> root) : root_(root) {}

public:
    /** Returns an independent descriptor of the recognized root.
     @return The root without additional validation.
    */
    [[nodiscard]] basic_item_view<Traits> root() const noexcept { return root_; }

    /** Requires a complete root and rejects trailing bytes.
     @param options Additional selected checks.
     @return Success or the first validation/framing failure.
    */
    [[nodiscard]] basic_result<void, Traits> validate(validation_options options = {}) const;
};

/** Default-capacity lazy item descriptor. */
using item_view = basic_item_view<default_traits>;
/** Default-capacity checked item descriptor. */
using validated_item_view = basic_validated_item_view<default_traits>;
/** Default-capacity lazy single-root document. */
using document_view = basic_document_view<default_traits>;

}  // namespace webcpp::data_formats::cbor::views

namespace webcpp::data_formats::cbor::detail {

/** Constructs and observes descriptors without exposing mutable public view state. */
struct view_access {
    /** Borrows a descriptor only for the duration of the caller's operation. */
    template <class Traits>
    static view_descriptor<Traits> const& get(views::basic_item_view<Traits> const& item) {
        return item.state_;
    }

    /** Constructs a descriptor with an already recognized header. */
    template <class Traits>
    static views::basic_item_view<Traits> item(view_descriptor<Traits> state) {
        return views::basic_item_view<Traits>(state);
    }

    /** Constructs a document around a recognized root. */
    template <class Traits>
    static views::basic_document_view<Traits> document(views::basic_item_view<Traits> root) {
        return views::basic_document_view<Traits>(root);
    }

    /** Constructs a checked item after successful complete validation. */
    template <class Traits>
    static views::basic_validated_item_view<Traits> checked(views::basic_item_view<Traits> item,
                                                            bytes_view bytes,
                                                            validation_options validation) {
        return views::basic_validated_item_view<Traits>(item, bytes, validation);
    }
};

}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor::views {

template <class Traits>
inline basic_result<void, Traits> basic_document_view<Traits>::validate(
    validation_options options) const {
    const auto& state = detail::view_access::get(root_);
    detail::traversal_state work{};
    const auto end = detail::scan_item<Traits>(state.input, state.value.start, state.options, work,
                                               state.depth, options);
    if (!end) {
        return end.error();
    }
    if (*end != state.input.size()) {
        return detail::failure<Traits>(errc::trailing_data, error_stage::syntax, *end, *end);
    }
    return {};
}

/** Recognizes the root header and leading tags without examining descendants.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param input Borrowed immutable encoded bytes that outlive every returned view.
 @param options Per-traversal resource limits.
 @return A lazy document or an initial-header/configuration diagnostic.
*/
template <class Traits = default_traits>
[[nodiscard]] inline basic_result<basic_document_view<Traits>, Traits> read(
    bytes_view input, read_options options = {}) {
    detail::traversal_state work{};
    const auto header = detail::read_header<Traits>(input, 0, options, work);
    if (!header) {
        return header.error();
    }
    const auto depth = detail::check_depth<Traits>(*header, 0, options);
    if (!depth) {
        return depth.error();
    }
    return detail::view_access::document(
        detail::view_access::item(detail::view_descriptor<Traits>{input, *header, options}));
}

/** Refuses accidental borrowed views of temporary owning ranges.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Range The temporary owning contiguous range.
 @param input The rejected temporary.
 @param options Per-traversal limits.
*/
template <class Traits = default_traits, class Range>
    requires(std::ranges::contiguous_range<Range> && !std::ranges::borrowed_range<Range>)
basic_result<basic_document_view<Traits>, Traits> read(Range&& input,
                                                       read_options options = {}) = delete;

/** Validates a complete single root before returning a known encoded extent.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param input Borrowed immutable bytes.
 @param reads Per-traversal resource limits.
 @param validation Additional selected checks.
 @return A checked item or the first structural, semantic or framing failure.
*/
template <class Traits = default_traits>
[[nodiscard]] inline basic_result<basic_validated_item_view<Traits>, Traits> read_item(
    bytes_view input, read_options reads = read_options(), validation_options validation = {}) {
    detail::traversal_state work{};
    const auto header = detail::read_header<Traits>(input, 0, reads, work);
    if (!header) {
        return header.error();
    }
    detail::structural_scanner<Traits> scanner(input, reads, validation, work, 0);
    const auto end = scanner.run(*header);
    if (!end) {
        return end.error();
    }
    if (*end != input.size()) {
        return detail::failure<Traits>(errc::trailing_data, error_stage::syntax, *end, *end);
    }
    const auto item =
        detail::view_access::item(detail::view_descriptor<Traits>{input, *header, reads});
    return detail::view_access::checked(item, input, validation);
}

/** Refuses checked views of temporary owning ranges.
 @tparam Traits Fixed storage and diagnostic capacities.
 @tparam Range The rejected owning contiguous range.
 @param input The rejected temporary.
 @param reads Per-traversal limits.
 @param validation Additional selected checks.
*/
template <class Traits = default_traits, class Range>
    requires(std::ranges::contiguous_range<Range> && !std::ranges::borrowed_range<Range>)
basic_result<basic_validated_item_view<Traits>, Traits> read_item(
    Range&& input, read_options reads = read_options(),
    validation_options validation = {}) = delete;

}  // namespace webcpp::data_formats::cbor::views

#endif  // WEBCPP_DATA_FORMATS_CBOR_VIEWS_ITEM_HPP
