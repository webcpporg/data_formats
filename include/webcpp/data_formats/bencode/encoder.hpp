// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_ENCODER_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_ENCODER_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/detail/write_packet.hpp>

#include <array>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory_resource>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace webcpp::data_formats::bencode {

/** Incremental serializer bound to a cursor over a borrowed source. */
class serializer;

namespace adapters::detail {
template <class Encoder>
struct wire_writer;
}  // namespace adapters::detail

namespace detail {
/** Suspends a pull cursor after one complete encoder operation. */
struct pull_sink {
    /** Whether the cursor has already submitted an operation this step. */
    bool emitted{};
    /** Keep a formatted number live across reads of a partial token. */
    std::array<char, std::numeric_limits<std::uintmax_t>::digits10 + 2> digits{};
};
}  // namespace detail

/** Exclusive storage for one previous key per open object. */
struct encoder_workspace {
    /** Keys in nested objects occupy adjacent segments. */
    buffer keys{};
};

/** Checks push-style events and sends canonical bytes to a borrowed sink.

 Submit exactly one root and call finish(). A refusal leaves earlier writes
 visible. The first failure remains sticky, so the caller can discard the
 incomplete output without repeating any write. Calls are synchronous and
 non-reentrant. For a push sink, reuse input spans as soon as the call
 returns. In a serializer cursor, keep borrowed bytes valid until the next
 step, completion or reset. After a sink exception, reset before reuse.
 @tparam Sink An all-or-error destination.
 @tparam Capacity Physical count of simultaneously open containers.
*/
template <class Sink, std::size_t Capacity = 64>
    requires(byte_sink_for<Sink> || std::same_as<Sink, detail::pull_sink>)
class encoder {
    friend class serializer;
    template <class Encoder>
    friend struct adapters::detail::wire_writer;

    struct frame {
        bool object{};
        bool awaiting_value{};
        bool schema_keys{};
        std::size_t count{};
        std::size_t key_start{};
    };

    Sink& sink_;
    detail::write_packet packet_;
    std::array<frame, Capacity> frames_{};
    std::size_t depth_{};
    bool started_{};
    // Null when the keys live in a caller workspace.
    std::pmr::memory_resource* resource_{};
    // The caller workspace, empty with a resource.
    buffer workspace_{};
    // Created on the first key that needs owned storage, never for a
    // workspace: the checked iterators of MSVC's debug library make a
    // standard container allocate through its resource when it is built.
    std::optional<std::pmr::vector<std::byte>> owned_;
    std::size_t used_{};

    void restart(serialize_options options) noexcept {
        packet_.reset(options);
        depth_ = used_ = 0;
        started_ = false;
    }

    buffer storage() noexcept { return owned_ ? buffer(*owned_) : workspace_; }

    result<void> grow(std::size_t required) {
        if (resource_ == nullptr) {
            return packet_.reject(errc::workspace_exhausted);
        }
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        try {
#endif
            if (!owned_) {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
                detail::probe_proxy(resource_);
#endif
                owned_.emplace(resource_);
            }
            if (required > owned_->max_size()) {
                return packet_.reject(errc::size_limit_exceeded);
            }
            owned_->resize(required);
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return packet_.reject(errc::allocation_failure);
        }
#endif
        return {};
    }

    result<void> retain(byte_view key, std::size_t start, bool schema) {
        if (key.size() > packet_.bounds.max_key_bytes - start) {
            return packet_.reject(errc::size_limit_exceeded);
        }
        auto const required = start + key.size();
        // A fixed permutation needs no previous key. Nested maps still inherit
        // the same logical prefix and key budget as in the pull serializer.
        if (schema) {
            used_ = required;
            return {};
        }
        auto keys = storage();
        if (required > keys.size()) {
            auto const grown = grow(required);
            if (!grown) {
                return grown.error();
            }
            keys = storage();
        }
        if (!key.empty()) {
            std::memcpy(keys.data() + start, key.data(), key.size());
        }
        used_ = required;
        return {};
    }

    result<void> start_value() {
        if (packet_.failure()) {
            return *packet_.failure();
        }
        if (depth_ == 0) {
            if (started_) {
                return packet_.reject(errc::trailing_data);
            }
            started_ = true;
            return {};
        }
        auto& parent = frames_[depth_ - 1];
        if (parent.object) {
            if (!parent.awaiting_value) {
                return packet_.reject(errc::invalid_dictionary_key);
            }
            parent.awaiting_value = false;
        } else if (parent.count >= packet_.bounds.max_array_elements) {
            return packet_.reject(errc::element_limit_exceeded);
        }
        ++parent.count;
        return {};
    }

    result<void> deliver(result<void> prepared) {
        if (!prepared) {
            return prepared.error();
        }
        if constexpr (std::same_as<Sink, detail::pull_sink>) {
            if (std::exchange(sink_.emitted, true)) {
                return packet_.reject(errc::invalid_state);
            }
            return {};
        } else {
            return packet_.send(sink_);
        }
    }

    result<void> open(bool object) {
        auto const ready = start_value();
        if (!ready) {
            return ready.error();
        }
        if (depth_ >= packet_.bounds.max_depth) {
            return packet_.reject(errc::depth_limit_exceeded);
        }
        if (depth_ >= Capacity) {
            return packet_.reject(errc::workspace_exhausted);
        }
        frames_[depth_++] = {.object = object, .key_start = used_};
        return deliver(packet_.marker(object ? 'd' : 'l'));
    }

    result<void> close(bool object) {
        if (packet_.failure()) {
            return *packet_.failure();
        }
        if (depth_ == 0 || frames_[depth_ - 1].object != object ||
            frames_[depth_ - 1].awaiting_value) {
            return packet_.reject(errc::invalid_state);
        }
        used_ = frames_[--depth_].key_start;
        return deliver(packet_.marker('e'));
    }

public:
    /** Uses the specified resource for saved object keys.

     The first request to the resource saves the first nonempty key.
     @param sink Destination for complete output segments.
     @param options Logical budgets for this root.
     @param resource Allocator for the active object keys.
     @pre The sink and the non-null resource outlive the encoder.
    */
    explicit encoder(Sink& sink, serialize_options options = serialize_options(),
                     std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : sink_(sink), packet_(options), resource_(resource) {}

    /** Binds exclusive workspace and never requests more key storage.
     @param sink Destination for complete output segments.
     @param options Logical budgets for this root.
     @param workspace Fixed storage for active object keys.
     @pre Sink and workspace outlive the encoder and do not overlap input.
    */
    encoder(Sink& sink, serialize_options options, encoder_workspace workspace)
        : sink_(sink), packet_(options), workspace_(workspace.keys) {}

    /** Discards pending work and the first failure, keeping the current limits.

     The accepted count starts again at zero. The sink retains its own state,
     including any bytes already written. Retained key capacity can be reused.
    */
    void reset() noexcept
        requires byte_sink_for<Sink>
    {
        restart({packet_.bounds});
    }

    /** Starts a new traversal with different limits, keeping the same sink.
     @param options Budgets for the new root.
    */
    void reset(serialize_options options) noexcept
        requires byte_sink_for<Sink>
    {
        restart(options);
    }

    /** Opens an array.
     @return Success when the opening array marker is accepted, or a diagnostic.
    */
    [[nodiscard]] result<void> begin_array() { return open(false); }

    /** Closes the innermost array.
     @return Success when the matching closing marker is accepted, or a diagnostic.
    */
    [[nodiscard]] result<void> end_array() { return close(false); }

    /** Opens an object requiring strictly increasing byte keys.
     @return Success when the object marker is accepted, or a diagnostic.
    */
    [[nodiscard]] result<void> begin_object() { return open(true); }

    /** Closes an object between complete pairs.
     @return Success on closing a complete object, or a diagnostic.
    */
    [[nodiscard]] result<void> end_object() { return close(true); }

    /** Checks order, saves the key before publishing it and expects one value.
     @param input Key payload without a length prefix.
     @return Success if the key was accepted, or a diagnostic.
    */
    [[nodiscard]] result<void> key(byte_view input) { return write_key(input, false); }

private:
    result<void> write_key(byte_view input, bool schema) {
        if (packet_.failure()) {
            return *packet_.failure();
        }
        if (depth_ == 0 || !frames_[depth_ - 1].object || frames_[depth_ - 1].awaiting_value) {
            return packet_.reject(errc::invalid_state);
        }
        auto& parent = frames_[depth_ - 1];
        if (parent.count >= packet_.bounds.max_dictionary_entries) {
            return packet_.reject(errc::element_limit_exceeded);
        }
        auto const prepared = packet_.string(input);
        if (!prepared) {
            return prepared.error();
        }
        // A dictionary consists entirely of schema keys or entirely of dynamic
        // keys. Never read storage skipped by an earlier schema submission.
        if (parent.count != 0 && parent.schema_keys != schema) {
            return packet_.reject(errc::invalid_state);
        }
        if (!schema && parent.count != 0) {
            auto const previous = storage().subspan(parent.key_start, used_ - parent.key_start);
            if (!byte_less{}(previous, input)) {
                return packet_.reject(byte_less{}(input, previous)
                                          ? errc::unordered_dictionary_keys
                                          : errc::duplicate_dictionary_key);
            }
        }
        auto const saved = retain(input, parent.key_start, schema);
        if (!saved) {
            return saved.error();
        }
        parent.schema_keys = schema;
        parent.awaiting_value = true;
        return deliver({});
    }

public:
    /** Accepts the raw octets of a sized character sequence as a key.
     @param input Key characters including any embedded zeroes.
     @return Success if the key was accepted, or a diagnostic.
    */
    [[nodiscard]] result<void> key(std::string_view input) { return key(as_bytes(input)); }

    /** Accepts an array as a key, dropping only a final terminator.
     @tparam N Key array extent, including any terminator.
     @param input Array supplying the key bytes.
     @return Success if the key was accepted, or a diagnostic.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): a string literal keeps its length in its type
    [[nodiscard]] result<void> key(char const (&input)[N]) {
        return key(std::string_view(input, N - (input[N - 1] == '\0')));
    }

    /** Writes a complete string, including its minimal decimal length.
     @param input Borrowed payload without a length prefix.
     @return Success after writing the length and payload, or a diagnostic.
    */
    [[nodiscard]] result<void> bytes(byte_view input) {
        auto const ready = start_value();
        if (!ready) {
            return ready.error();
        }
        return deliver(packet_.string(input));
    }

    /** Validates an exact decimal including any minus sign, without delimiters.
     @param decimal Canonical signed decimal spelling without wire markers.
     @return Success after writing the integer, or a diagnostic.
    */
    [[nodiscard]] result<void> integer(std::string_view decimal) {
        auto const ready = start_value();
        if (!ready) {
            return ready.error();
        }
        return deliver(packet_.integer(decimal));
    }

    /** Validates the entire array, excluding only a final terminator.
     @tparam N Decimal array extent, including any terminator.
     @param decimal Array containing the decimal spelling without wire markers.
     @return Success after writing the integer, or a diagnostic.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): a string literal keeps its length in its type
    [[nodiscard]] result<void> integer(char const (&decimal)[N]) {
        return integer(std::string_view(decimal, N - (decimal[N - 1] == '\0')));
    }

    /** Formats a machine integer using bounded local storage.
     @tparam I Integer target no wider than std::uintmax_t.
     @param number Integral value to write.
     @return Success after writing the integer, or a diagnostic.
    */
    template <integer_target I>
        requires(sizeof(I) <= sizeof(std::uintmax_t))
    [[nodiscard]] result<void> integer(I number) {
        std::array<char, std::numeric_limits<I>::digits10 + 2> local{};
        auto const decimal = [&] -> std::span<char> {
            if constexpr (std::same_as<Sink, detail::pull_sink>) {
                static_assert(local.size() <= std::tuple_size_v<decltype(sink_.digits)>);
                return sink_.digits;
            } else {
                return local;
            }
        }();
        auto const end =
            boost::charconv::to_chars(decimal.data(), decimal.data() + decimal.size(), number);
        return integer(
            std::string_view(decimal.data(), static_cast<std::size_t>(end.ptr - decimal.data())));
    }

    /** Tests whether the encoder has delivered an entire root.
     @return True after the last byte of a single complete root and before any error.
    */
    [[nodiscard]] bool done() const noexcept {
        return started_ && depth_ == 0 && packet_.empty() && !packet_.failure();
    }

    /** Tests whether the next operation must be a key or the end of an object.

     A generic forwarder uses this to route one byte string either to key()
     or to bytes(). It reflects accepted operations only.
     @return True when the innermost open container is an object without a
     pending key, false at the root, in an array or after a key.
    */
    [[nodiscard]] bool expects_key() const noexcept {
        return depth_ != 0 && frames_[depth_ - 1].object && !frames_[depth_ - 1].awaiting_value;
    }

    /** Reports a missing root, unfinished container or the first prior failure.
     @return Success for exactly one complete root, or a diagnostic.
    */
    [[nodiscard]] result<void> finish() {
        if (packet_.failure()) {
            return *packet_.failure();
        }
        if (!started_ || depth_ != 0) {
            return packet_.reject(errc::incomplete_document);
        }
        return {};
    }

    /** Returns the length of the prefix accepted by this sink.
     @return Total bytes accepted, including any prefix before a failure.
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return packet_.total(); }
};

}  // namespace webcpp::data_formats::bencode

#endif  // WEBCPP_DATA_FORMATS_BENCODE_ENCODER_HPP
