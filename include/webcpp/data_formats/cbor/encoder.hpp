// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ENCODER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ENCODER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/profile.hpp>
#include <webcpp/data_formats/cbor/detail/utf8.hpp>
#include <webcpp/data_formats/cbor/options.hpp>
#include <webcpp/data_formats/cbor/sink.hpp>

#include <array>
#include <concepts>
#include <cstring>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::cbor {

namespace detail {

/** Preferred length in bytes of a CBOR head with an unsigned argument. */
constexpr std::size_t head_size(std::uint64_t value) noexcept {
    if (value < 24) {
        return 1;
    }
    if (value <= 0xff) {
        return 2;
    }
    if (value <= 0xffff) {
        return 3;
    }
    return value <= 0xffffffffULL ? 5 : 9;
}

/** A CBOR head shared by the streaming encoder, complete writes and key comparison. */
struct encoded_head {
    /** Initial byte followed by the big-endian payload. */
    std::array<std::uint8_t, 9> bytes{};
    /** Used prefix including the initial byte. */
    std::size_t size{};

    /** Fill the bytes following the initial byte. */
    void payload(std::uint64_t value) noexcept {
        for (std::size_t i = size - 1; i != 0; --i) {
            bytes[i] = static_cast<std::uint8_t>(value);
            value >>= 8U;
        }
    }

    /** Encode the shortest unsigned argument for this major type. */
    encoded_head(std::uint8_t major, std::uint64_t value) noexcept : size(head_size(value)) {
        const auto base = static_cast<unsigned>(major) << 5U;
        if (size == 1) {
            bytes[0] = static_cast<std::uint8_t>(base | value);
            return;
        }
        unsigned additional = 27;
        if (size == 2) {
            additional = 24;
        } else if (size == 3) {
            additional = 25;
        } else if (size == 5) {
            additional = 26;
        }
        bytes[0] = static_cast<std::uint8_t>(base | additional);
        payload(value);
    }

    /** Preserve the selected floating width and bit pattern. */
    explicit encoded_head(float_bits value) noexcept {
        if (value.width == float_width::binary16) {
            size = 3;
            bytes[0] = 0xf9;
        } else if (value.width == float_width::binary32) {
            size = 5;
            bytes[0] = 0xfa;
        } else {
            size = 9;
            bytes[0] = 0xfb;
        }
        payload(value.bits);
    }

    /** Borrow the exact encoded prefix. */
    [[nodiscard]] bytes_view data() const noexcept { return bytes_view(bytes).first(size); }

    /** Expose the same bytes to the dynamic key comparator. */
    [[nodiscard]] std::string_view view() const noexcept {
        return {reinterpret_cast<char const*>(bytes.data()), size};
    }
};

}  // namespace detail

namespace adapters {
template <class Encoder>
struct event_writer;
}  // namespace adapters

/** A synchronous sink accepting each entire span or reporting failure without a partial write.
 @tparam Sink The concrete value-owned output sink.
 @tparam Traits The matching diagnostic capacity policy.
*/
template <class Sink, class Traits>
concept byte_sink_for = requires(Sink& sink, bytes_view bytes) {
    { sink.write(bytes) } -> std::same_as<basic_result<void, Traits>>;
};

/** A sink that can reference caller payload instead of copying it.

 The encoder passes only string payload supplied by its caller to write_borrowed,
 never its own header bytes. With such a sink, that payload must stay alive and
 unchanged until the sink has delivered it.
 @tparam Sink The concrete value-owned output sink.
 @tparam Traits The matching diagnostic capacity policy.
*/
template <class Sink, class Traits>
concept borrowing_sink_for = byte_sink_for<Sink, Traits> && requires(Sink& sink, bytes_view bytes) {
    { sink.write_borrowed(bytes) } -> std::same_as<basic_result<void, Traits>>;
};

/** A bounded streaming CBOR encoder with a sticky first failure.
 @tparam Sink Concrete synchronous all-or-error sink owned by value.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Sink, class Traits = default_traits>
    requires byte_sink_for<Sink, Traits>
class basic_encoder {
    friend struct adapters::event_writer<basic_encoder>;

    /** One open container or string. */
    struct frame {
        /** Array, map, text or bytes major type. */
        std::uint8_t major{};
        /** Whether this value uses indefinite length. */
        bool indefinite{};
        /** Declared elements, pairs or payload bytes. */
        std::uint64_t declared{};
        /** Completed elements, pairs or payload bytes. */
        std::uint64_t observed{};
        /** Whether a completed map key awaits its value. */
        bool value_pending{};
        /** Whether an indefinite string currently has an open encoded chunk. */
        bool chunk_open{};
        /** Remaining bytes in the current logical or encoded chunk. */
        std::uint64_t chunk_remaining{};
        /** Completed encoded chunks. */
        std::uint64_t chunk_index{};
        /** UTF-8 state scoped to one logical or encoded chunk. */
        detail::utf8_state utf8{};
        /** Previous key's retained arena interval. */
        std::size_t previous_offset{}, previous_size{};
        /** Current key's independently retained arena interval. */
        std::size_t current_offset{}, current_size{};
        /** Whether this map captures bytes for its current key. */
        bool key_open{};
    };

    /** Explicit output ownership. */
    Sink sink_;
    /** Encoding policy and bounded limits. */
    encode_options options_;
    /** Explicit caller-owned deterministic-key arena binding. */
    encoding_workspace workspace_;
    /** Open structural frames with one extra terminal string frame. */
    std::array<frame, Traits::max_depth + 1> stack_{};
    /** Open frame count. */
    std::size_t stack_size_{};
    /** Open array/map depth. */
    std::size_t depth_{};
    /** Pending leading tags of the next value. */
    std::size_t tags_{};
    /** Accepted bytes emitted during this encoder operation. */
    std::size_t written_{};
    /** Bytes occupied by all live map-key intervals. */
    std::size_t arena_used_{};
    /** Whether the single root has completed. */
    bool root_complete_{};
    /** Whether finish has successfully committed this operation. */
    bool finished_{};
    /** First failure retained until explicit sink reset. */
    std::optional<basic_diagnostic<Traits>> failure_{};

    /** Creates output diagnostics with owned structural paths and no fabricated input offset. */
    [[nodiscard]] basic_diagnostic<Traits> error(errc code,
                                                 error_stage stage = error_stage::output) const {
        auto result = detail::failure<Traits>(code, stage);
        for (std::size_t i = 0; i < stack_size_; ++i) {
            auto const& current = stack_[i];
            if (current.major == 4) {
                result.append({path_kind::array_element, current.observed});
            } else if (current.major == 5) {
                result.append({
                    current.value_pending ? path_kind::map_value : path_kind::map_key,
                    current.observed,
                });
            } else if (current.indefinite) {
                result.append({path_kind::string_chunk, current.chunk_index});
            }
        }
        return result;
    }

    /** Records and returns only the first failure. */
    basic_diagnostic<Traits> poison(basic_diagnostic<Traits> diagnostic) {
        if (!failure_) {
            failure_ = diagnostic;
        }
        return *failure_;
    }

    /** Checks options before any output or structural mutation. */
    basic_result<void, Traits> configuration() {
        if (failure_) {
            return *failure_;
        }
        if (options_.max_depth.value_or(Traits::max_depth) > Traits::max_depth ||
            options_.max_tags_per_item.value_or(Traits::max_tags_per_item) >
                Traits::max_tags_per_item) {
            return poison(error(errc::invalid_options, error_stage::resource));
        }
        return {};
    }

    /** Checks every consuming write's sticky state and completion boundary. */
    basic_result<void, Traits> ready() {
        const auto configured = configuration();
        if (!configured) {
            return configured.error();
        }
        if (finished_) {
            return poison(error(errc::invalid_state));
        }
        return {};
    }

    /** Checks whether the current structural position accepts a new item or leading tag. */
    basic_result<void, Traits> before_item() {
        const auto state = ready();
        if (!state) {
            return state.error();
        }
        if (stack_size_ == 0) {
            if (root_complete_) {
                return poison(error(errc::invalid_state));
            }
            return {};
        }
        auto& parent = stack_[stack_size_ - 1];
        if (parent.major < 4 ||
            (!parent.indefinite && parent.observed == parent.declared && !parent.value_pending)) {
            return poison(error(errc::invalid_state));
        }
        if (options_.profile != encoding_profile::general && parent.major == 5 &&
            !parent.value_pending && !parent.key_open) {
            parent.current_offset = arena_used_;
            parent.current_size = 0;
            parent.key_open = true;
        }
        return {};
    }

    /** Compacts one released key interval and relocates every other live interval. */
    void release_key(std::size_t offset, std::size_t size) noexcept {
        if (size == 0) {
            return;
        }
        std::memmove(workspace_.key_bytes.data() + offset,
                     workspace_.key_bytes.data() + offset + size, arena_used_ - offset - size);
        for (std::size_t i = 0; i < stack_size_; ++i) {
            auto& current = stack_[i];
            if (current.previous_size != 0 && current.previous_offset >= offset + size) {
                current.previous_offset -= size;
            }
            if (current.key_open && current.current_offset >= offset + size) {
                current.current_offset -= size;
            }
        }
        arena_used_ -= size;
    }

    /** Inserts one copied emission into a contiguous current key, relocating other intervals. */
    void capture(frame& owner, bytes_view bytes) noexcept {
        if (bytes.empty()) {
            return;
        }
        const auto insertion = owner.current_offset + owner.current_size;
        std::memmove(workspace_.key_bytes.data() + insertion + bytes.size(),
                     workspace_.key_bytes.data() + insertion, arena_used_ - insertion);
        for (std::size_t i = 0; i < stack_size_; ++i) {
            auto& current = stack_[i];
            if (current.previous_size != 0 && current.previous_offset >= insertion) {
                current.previous_offset += bytes.size();
            }
            if (&current != &owner && current.key_open && current.current_offset >= insertion) {
                current.current_offset += bytes.size();
            }
        }
        std::memcpy(workspace_.key_bytes.data() + insertion, bytes.data(), bytes.size());
        owner.current_size += bytes.size();
        arena_used_ += bytes.size();
    }

    /** Compares and retains the current key only after its complete encoded extent is known. */
    basic_result<void, Traits> finish_key(frame& parent) {
        if (!parent.key_open) {
            return {};
        }
        if (parent.previous_size != 0) {
            const bytes_view arena = workspace_.key_bytes;
            if (detail::compare_keys(arena.subspan(parent.previous_offset, parent.previous_size),
                                     arena.subspan(parent.current_offset, parent.current_size),
                                     options_.profile) >= 0) {
                return poison(error(errc::non_deterministic_encoding, error_stage::validation));
            }
            const auto offset = parent.previous_offset;
            const auto size = parent.previous_size;
            parent.previous_size = 0;
            release_key(offset, size);
        }
        parent.previous_offset = parent.current_offset;
        parent.previous_size = parent.current_size;
        parent.current_size = 0;
        parent.key_open = false;
        return {};
    }

    /** Writes one entire span and accounts for it only after sink success.
     @param bytes Encoded bytes.
     @param payload Whether the bytes are caller payload a borrowing sink may reference.
    */
    basic_result<void, Traits> emit(bytes_view bytes, bool payload = false) {
        if (bytes.size() > options_.max_output_bytes - written_) {
            return poison(error(errc::size_limit, error_stage::resource));
        }
        std::size_t captures = 0;
        if (options_.profile != encoding_profile::general) {
            for (std::size_t i = 0; i < stack_size_; ++i) {
                captures += stack_[i].key_open ? 1 : 0;
            }
        }
        if (captures != 0 &&
            bytes.size() > (workspace_.key_bytes.size() - arena_used_) / captures) {
            return poison(error(errc::workspace_too_small, error_stage::resource));
        }
        const auto result = [&] {
            if constexpr (borrowing_sink_for<Sink, Traits>) {
                if (payload) {
                    return sink_.write_borrowed(bytes);
                }
            }
            static_cast<void>(payload);
            return sink_.write(bytes);
        }();
        if (!result) {
            auto diagnostic = result.error();
            if (diagnostic.path_size == 0) {
                const auto context = error(errc::invalid_state);
                diagnostic.path = context.path;
                diagnostic.path_size = context.path_size;
                diagnostic.path_truncated = context.path_truncated;
            }
            return poison(diagnostic);
        }
        if (captures != 0) {
            for (std::size_t i = 0; i < stack_size_; ++i) {
                if (stack_[i].key_open) {
                    capture(stack_[i], bytes);
                }
            }
        }
        written_ += bytes.size();
        return {};
    }

    /** Writes the shortest representation of an unsigned wire argument. */
    basic_result<void, Traits> argument(std::uint8_t major, std::uint64_t value) {
        return emit(detail::encoded_head(major, value).data());
    }

    /** Records a complete value after its final bytes were accepted. */
    basic_result<void, Traits> complete_item() {
        tags_ = 0;
        if (stack_size_ == 0) {
            root_complete_ = true;
            return {};
        }
        auto& parent = stack_[stack_size_ - 1];
        if (parent.major == 5 && !parent.value_pending) {
            const auto checked = finish_key(parent);
            if (!checked) {
                return checked.error();
            }
            parent.value_pending = true;
        } else {
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            if (parent.observed == (std::numeric_limits<std::uint64_t>::max)()) {
                return poison(error(errc::size_limit, error_stage::resource));
            }
            parent.value_pending = false;
            ++parent.observed;
        }
        return {};
    }

    /** Writes a complete scalar argument. */
    basic_result<void, Traits> scalar(std::uint8_t major, std::uint64_t value) {
        const auto allowed = before_item();
        if (!allowed) {
            return allowed.error();
        }
        const auto emitted = argument(major, value);
        if (!emitted) {
            return emitted.error();
        }
        return complete_item();
    }

    /** Check and emit the opening argument before committing a new item. */
    basic_result<void, Traits> open_head(std::uint8_t major, std::uint64_t declared,
                                         bool indefinite_length) {
        const auto allowed = before_item();
        if (!allowed) {
            return allowed.error();
        }
        if ((major >= 4 && depth_ >= options_.max_depth.value_or(Traits::max_depth)) ||
            stack_size_ == stack_.size()) {
            return poison(error(errc::depth_limit, error_stage::resource));
        }
        if (major < 4 && !indefinite_length &&
            (declared > options_.max_string_bytes ||
             // NOLINTNEXTLINE(readability-redundant-parentheses)
             declared > (std::numeric_limits<std::size_t>::max)())) {
            return poison(error(errc::size_limit, error_stage::resource));
        }
        if (indefinite_length && options_.profile != encoding_profile::general) {
            return poison(error(errc::non_deterministic_encoding, error_stage::validation));
        }
        if (indefinite_length) {
            const auto initial =
                static_cast<std::uint8_t>((static_cast<unsigned>(major) << 5U) | 31U);
            const std::array<std::uint8_t, 1> opening{initial};
            return emit(opening);
        }
        return argument(major, declared);
    }

    /** Opens a container or string using explicit fixed frame capacity. */
    basic_result<void, Traits> open(std::uint8_t major, std::uint64_t declared,
                                    bool indefinite_length) {
        const auto emitted = open_head(major, declared, indefinite_length);
        if (!emitted) {
            return emitted.error();
        }
        frame current{};
        current.major = major;
        current.indefinite = indefinite_length;
        current.declared = declared;
        current.chunk_remaining = declared;
        current.chunk_open = major < 4 && !indefinite_length;
        stack_[stack_size_++] = current;
        if (major >= 4) {
            ++depth_;
        }
        tags_ = 0;
        return {};
    }

    /** Closes a fully balanced array or map. */
    basic_result<void, Traits> close_container(std::uint8_t major) {
        const auto state = ready();
        if (!state) {
            return state.error();
        }
        if (stack_size_ == 0 || stack_[stack_size_ - 1].major != major || tags_ != 0) {
            return poison(error(errc::invalid_state));
        }
        auto const& current = stack_[stack_size_ - 1];
        if (current.value_pending ||
            (!current.indefinite && current.observed != current.declared)) {
            return poison(error(errc::invalid_state));
        }
        if (current.indefinite) {
            const std::array<std::uint8_t, 1> stop{0xff};
            const auto emitted = emit(stop);
            if (!emitted) {
                return emitted.error();
            }
        }
        if (current.previous_size != 0) {
            release_key(current.previous_offset, current.previous_size);
        }
        --stack_size_;
        --depth_;
        return complete_item();
    }

    /** Opens one definite encoded chunk inside an indefinite string. */
    basic_result<void, Traits> open_chunk(std::uint8_t major, std::uint64_t size) {
        const auto state = ready();
        if (!state) {
            return state.error();
        }
        if (stack_size_ == 0 || stack_[stack_size_ - 1].major != major ||
            !stack_[stack_size_ - 1].indefinite || stack_[stack_size_ - 1].chunk_open) {
            return poison(error(errc::invalid_state));
        }
        auto& current = stack_[stack_size_ - 1];
        if (size > options_.max_string_bytes - current.observed ||
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            size > (std::numeric_limits<std::size_t>::max)()) {
            return poison(error(errc::size_limit, error_stage::resource));
        }
        const auto emitted = argument(major, size);
        if (!emitted) {
            return emitted.error();
        }
        current.chunk_open = true;
        current.chunk_remaining = size;
        current.utf8 = {};
        return {};
    }

    /** Write a complete definite string, preserving single-part failure order. */
    basic_result<void, Traits> whole_string(std::uint8_t major, bytes_view bytes) {
        if constexpr (!std::same_as<Sink, basic_counting_sink<Traits>> &&
                      !std::same_as<Sink, basic_span_sink<Traits>>) {
            // A user sink can throw on the payload after accepting the head.
            // Retain the open frame, including any borrowed part's UTF-8 state.
            const auto started = open(major, bytes.size(), false);
            if (!started) {
                return started.error();
            }
            const auto written = part(major, bytes);
            if (!written) {
                return written.error();
            }
            return close_string(major);
        }
        // Built-in sinks cannot suspend or throw. Avoid a transient frame.
        const auto opened = open_head(major, bytes.size(), false);
        if (!opened) {
            return opened.error();
        }
        tags_ = 0;
        detail::utf8_state utf8;
        if (major == 3 && utf8.push_span(bytes) != bytes.size()) {
            return poison(error(errc::invalid_utf8, error_stage::text));
        }
        const auto emitted = emit(bytes, true);
        if (!emitted) {
            return emitted.error();
        }
        if (!utf8.complete()) {
            return poison(error(errc::invalid_utf8, error_stage::text));
        }
        return complete_item();
    }

    /** Validates and emits one payload part without buffering the string.
     @tparam Borrow Whether a borrowing sink may retain the payload until delivery.
    */
    template <bool Borrow = true>
    basic_result<void, Traits> part(std::uint8_t major, bytes_view bytes) {
        const auto state = ready();
        if (!state) {
            return state.error();
        }
        if (stack_size_ == 0 || stack_[stack_size_ - 1].major != major ||
            !stack_[stack_size_ - 1].chunk_open) {
            return poison(error(errc::invalid_state));
        }
        auto& current = stack_[stack_size_ - 1];
        if (bytes.size() > current.chunk_remaining) {
            return poison(error(errc::invalid_state));
        }
        if (major == 3 && current.utf8.push_span(bytes) != bytes.size()) {
            return poison(error(errc::invalid_utf8, error_stage::text));
        }
        const auto emitted = emit(bytes, Borrow);
        if (!emitted) {
            return emitted.error();
        }
        current.chunk_remaining -= bytes.size();
        current.observed += bytes.size();
        return {};
    }

    /** Checks a chunk boundary and prevents UTF-8 scalars from crossing encoded chunks. */
    basic_result<void, Traits> close_chunk(std::uint8_t major) {
        const auto state = ready();
        if (!state) {
            return state.error();
        }
        if (stack_size_ == 0 || stack_[stack_size_ - 1].major != major ||
            !stack_[stack_size_ - 1].indefinite || !stack_[stack_size_ - 1].chunk_open ||
            stack_[stack_size_ - 1].chunk_remaining != 0) {
            return poison(error(errc::invalid_state));
        }
        auto& current = stack_[stack_size_ - 1];
        if (major == 3 && !current.utf8.complete()) {
            return poison(error(errc::invalid_utf8, error_stage::text));
        }
        current.chunk_open = false;
        ++current.chunk_index;
        return {};
    }

    /** Closes one complete definite or indefinite string. */
    basic_result<void, Traits> close_string(std::uint8_t major) {
        const auto state = ready();
        if (!state) {
            return state.error();
        }
        if (stack_size_ == 0 || stack_[stack_size_ - 1].major != major || tags_ != 0) {
            return poison(error(errc::invalid_state));
        }
        auto const& current = stack_[stack_size_ - 1];
        if ((current.indefinite && current.chunk_open) ||
            (!current.indefinite && current.chunk_remaining != 0)) {
            return poison(error(errc::invalid_state));
        }
        if (major == 3 && !current.indefinite && !current.utf8.complete()) {
            return poison(error(errc::invalid_utf8, error_stage::text));
        }
        if (current.indefinite) {
            const std::array<std::uint8_t, 1> stop{0xff};
            const auto emitted = emit(stop);
            if (!emitted) {
                return emitted.error();
            }
        }
        --stack_size_;
        return complete_item();
    }

public:
    /** The exact fixed-capacity policy exposed to value adapters. */
    using traits_type = Traits;

    /** Reports the selected profile to direct value adapters.
     @return The explicit general or deterministic encoding profile.
    */
    [[nodiscard]] encoding_profile profile() const noexcept { return options_.profile; }

    /** Owns an explicit sink, profile and optional deterministic-key arena.
     @param sink Synchronous sink receiving complete byte spans.
     @param options Runtime profile and bounded resource limits.
     @param workspace Exclusive caller-owned key storage for deterministic encoding.
    */
    explicit basic_encoder(Sink sink, encode_options options = encode_options(),
                           encoding_workspace workspace = {})
        : sink_(std::move(sink)), options_(options), workspace_(workspace) {}

    /** Encodes a nonnegative integer exactly.
     @param value The complete unsigned value.
     @return Success or the sticky first output/state diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> unsigned_integer(std::uint64_t value) {
        return scalar(0, value);
    }

    /** Encodes the integer -1-argument without signed overflow.
     @param argument The complete unsigned CBOR argument.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> negative_integer(std::uint64_t argument) {
        return scalar(1, argument);
    }

    /** Encodes raw IEEE bits without loading signaling NaNs.
     @param value Exact width and payload, with unused bits zero.
     @return Success or a representation/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> floating_point(float_bits value) {
        const auto allowed = before_item();
        if (!allowed) {
            return allowed.error();
        }
        if (!detail::valid_float_bits(value)) {
            return poison(error(errc::number_out_of_range, error_stage::conversion));
        }
        if (options_.profile != encoding_profile::general) {
            value = detail::preferred_float(value);
        }
        const auto emitted = emit(detail::encoded_head(value).data());
        if (!emitted) {
            return emitted.error();
        }
        return complete_item();
    }

    /** Encodes a boolean.
     @param value The boolean value.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> boolean(bool value) {
        return scalar(7, value ? 21 : 20);
    }

    /** Encodes null.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> null() { return scalar(7, 22); }

    /** Encodes undefined.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> undefined() { return scalar(7, 23); }

    /** Encodes an unassigned legal simple value.
     @param value A code in 0-19 or 32-255.
     @return Success or invalid_simple_value without implicit boolean/null conversion.
    */
    [[nodiscard]] basic_result<void, Traits> simple(std::uint8_t value) {
        const auto state = ready();
        if (!state) {
            return state.error();
        }
        if (value >= 20 && value < 32) {
            return poison(error(errc::invalid_simple_value));
        }
        return scalar(7, value);
    }

    /** Encodes a leading tag without completing a value.
     @param value Exact unsigned tag number.
     @return Success or a tag-limit/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> tag(std::uint64_t value) {
        const auto allowed = before_item();
        if (!allowed) {
            return allowed.error();
        }
        if (tags_ >= options_.max_tags_per_item.value_or(Traits::max_tags_per_item)) {
            return poison(error(errc::tag_limit, error_stage::resource));
        }
        const auto emitted = argument(6, value);
        if (!emitted) {
            return emitted.error();
        }
        ++tags_;
        return {};
    }

    /** Opens a definite array.
     @param size Declared element count.
     @return Success or a resource/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_array(std::uint64_t size) {
        return open(4, size, false);
    }

    /** Opens an indefinite array in a profile that permits it.
     @param selector The explicit indefinite-length selector.
     @return Success or a profile/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_array(indefinite_t selector) {
        static_cast<void>(selector);
        return open(4, 0, true);
    }

    /** Closes a balanced array after its declared contents.
     @return Success or a count/balance/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> end_array() { return close_container(4); }

    /** Opens a definite map.
     @param size Declared pair count.
     @return Success or a resource/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_map(std::uint64_t size) {
        return open(5, size, false);
    }

    /** Opens an indefinite map in a profile that permits it.
     @param selector The explicit indefinite-length selector.
     @return Success or a profile/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_map(indefinite_t selector) {
        static_cast<void>(selector);
        return open(5, 0, true);
    }

    /** Closes a balanced map after its declared contents.
     @return Success or a count/balance/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> end_map() { return close_container(5); }

    /** Opens a definite text string for streaming payload parts.
     @param size Exact declared payload bytes.
     @return Success or a resource/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_text(std::uint64_t size) {
        return open(3, size, false);
    }

    /** Opens an indefinite text string requiring explicit encoded chunks.
     @param selector The explicit indefinite-length selector.
     @return Success or a profile/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_text(indefinite_t selector) {
        static_cast<void>(selector);
        return open(3, 0, true);
    }

    /** Supplies payload bytes to the active logical or encoded chunk.
     @param fragment Borrowed payload valid during this call, or until delivery by a borrowing sink.
     @return Success or a text/count/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> text_part(std::string_view fragment) {
        return part(
            3, bytes_view(reinterpret_cast<std::uint8_t const*>(fragment.data()), fragment.size()));
    }

    /** Opens one definite encoded chunk of an indefinite string.
     @param size Exact payload bytes of this chunk.
     @return Success or a resource/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_text_chunk(std::uint64_t size) {
        return open_chunk(3, size);
    }

    /** Closes the active complete encoded chunk.
     @return Success or a text/count/state diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> end_text_chunk() { return close_chunk(3); }

    /** Closes a complete text string.
     @return Success or a text/count/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> end_text() { return close_string(3); }

    /** Writes one entire definite text string.
     @param value Payload disjoint from output and key workspace, borrowed as for parts.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> text(std::string_view value) {
        return whole_string(
            3, bytes_view(reinterpret_cast<std::uint8_t const*>(value.data()), value.size()));
    }

    /** Writes one complete encoded chunk inside an indefinite text string.
     @param value Payload disjoint from output and workspace, borrowed as for parts.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> text_chunk(std::string_view value) {
        const auto opened = begin_text_chunk(value.size());
        if (!opened) {
            return opened.error();
        }
        const auto written = text_part(value);
        if (!written) {
            return written.error();
        }
        return end_text_chunk();
    }

    /** Opens a definite bytes string for streaming payload parts.
     @param size Exact declared payload bytes.
     @return Success or a resource/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_bytes(std::uint64_t size) {
        return open(2, size, false);
    }

    /** Opens an indefinite bytes string requiring explicit encoded chunks.
     @param selector The explicit indefinite-length selector.
     @return Success or a profile/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_bytes(indefinite_t selector) {
        static_cast<void>(selector);
        return open(2, 0, true);
    }

    /** Supplies payload bytes to the active logical or encoded chunk.
     @param fragment Borrowed payload valid during this call, or until delivery by a borrowing sink.
     @return Success or a text/count/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> bytes_part(bytes_view fragment) {
        return part(2, fragment);
    }

    /** Opens one definite encoded chunk of an indefinite string.
     @param size Exact payload bytes of this chunk.
     @return Success or a resource/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> begin_bytes_chunk(std::uint64_t size) {
        return open_chunk(2, size);
    }

    /** Closes the active complete encoded chunk.
     @return Success or a text/count/state diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> end_bytes_chunk() { return close_chunk(2); }

    /** Closes a complete bytes string.
     @return Success or a text/count/state/output diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> end_bytes() { return close_string(2); }

    /** Writes one entire definite bytes string.
     @param value Payload disjoint from output and key workspace, borrowed as for parts.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> bytes(bytes_view value) {
        return whole_string(2, value);
    }

    /** Writes one complete encoded chunk inside an indefinite bytes string.
     @param value Payload disjoint from output and workspace, borrowed as for parts.
     @return Success or the sticky first diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> bytes_chunk(bytes_view value) {
        const auto opened = begin_bytes_chunk(value.size());
        if (!opened) {
            return opened.error();
        }
        const auto written = bytes_part(value);
        if (!written) {
            return written.error();
        }
        return end_bytes_chunk();
    }

    /** Commits one balanced complete root and reports accepted output bytes.
     @return The emitted count or the sticky first diagnostic.
     @note Repeated successful finish returns the same count.
    */
    [[nodiscard]] basic_result<std::size_t, Traits> finish() {
        const auto configured = configuration();
        if (!configured) {
            return configured.error();
        }
        if (finished_) {
            return written_;
        }
        if (!root_complete_ || stack_size_ != 0 || tags_ != 0) {
            return poison(error(errc::invalid_state));
        }
        finished_ = true;
        return written_;
    }

    /** Reports accepted bytes without conflating them with input error offsets.
     @return Bytes emitted since construction or the latest reset.
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return written_; }

    /** Reports whether one complete root was accepted, before or after finish.
     @return True once the root's final bytes were accepted and no failure is retained.
    */
    [[nodiscard]] bool done() const noexcept { return root_complete_ && !failure_; }

    /** Rebinds a fresh or explicitly repositioned sink while retaining policy and arena.
     @param replacement The sink for the new operation.
    */
    void reset(Sink replacement) { reset(std::move(replacement), options_, workspace_); }

    /** Rebinds all operation state and clears the sticky failure.
     @param replacement Fresh or explicitly repositioned sink.
     @param options New runtime policy.
     @param workspace New exclusive key arena binding.
    */
    void reset(Sink replacement, encode_options options, encoding_workspace workspace) {
        sink_ = std::move(replacement);
        options_ = options;
        workspace_ = workspace;
        stack_ = {};
        stack_size_ = 0;
        depth_ = 0;
        tags_ = 0;
        written_ = 0;
        arena_used_ = 0;
        root_complete_ = false;
        finished_ = false;
        failure_.reset();
    }
};

/** Default-capacity encoder into caller-owned span storage. */
using bytes_encoder = basic_encoder<span_sink>;

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_ENCODER_HPP
