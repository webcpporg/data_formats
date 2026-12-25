// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_ENCODER_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_ENCODER_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/detail/float.hpp>
#include <webcpp/data_formats/message_pack/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/sink.hpp>
#include <webcpp/data_formats/message_pack/timestamp.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <boost/container/small_vector.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory_resource>
#include <new>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::message_pack {

namespace adapters {
template <class Encoder>
struct event_writer;
}  // namespace adapters

/** Caller storage for the map keys the deterministic profile compares.

    The encoder retains the encoding of the previous key of each open map
    (and of whole keys that are themselves containers) to check the order.
    With a workspace it never allocates for them; a key that does not fit
    is workspace_exhausted.
*/
struct encoder_workspace {
    /** Bytes kept alive, and not shared, as long as the encoder. */
    buffer keys{};
};

namespace detail {

/** Whether a format can hold an integer.
    @param f Requested format.
    @param negative Sign.
    @param bits Value, two's complement when negative.
    @return True when the format belongs to the int family and holds the value.
*/
[[nodiscard]] constexpr bool holds_integer(format f, bool negative, std::uint64_t bits) noexcept {
    auto const value = static_cast<std::int64_t>(bits);
    switch (f) {
        case format::positive_fixint: return !negative && bits <= 0x7f;
        case format::negative_fixint: return negative && value >= -32;
        case format::uint8: return !negative && bits <= 0xff;
        case format::uint16: return !negative && bits <= 0xffff;
        case format::uint32: return !negative && bits <= 0xffffffffULL;
        case format::uint64: return !negative;
        case format::int8: return negative ? value >= -128 : bits <= 0x7f;
        case format::int16: return negative ? value >= -32768 : bits <= 0x7fff;
        case format::int32: return negative ? value >= -2147483648LL : bits <= 0x7fffffffULL;
        case format::int64: return negative || bits <= 0x7fffffffffffffffULL;
        default: return false;
    }
}

/** The smallest format of an integer; non-negative values use the uint family.
    @param negative Sign.
    @param bits Value, two's complement when negative.
    @return The minimal format.
*/
[[nodiscard]] constexpr format minimal_integer(bool negative, std::uint64_t bits) noexcept {
    if (!negative) {
        if (bits <= 0x7f) {
            return format::positive_fixint;
        }
        if (bits <= 0xff) {
            return format::uint8;
        }
        if (bits <= 0xffff) {
            return format::uint16;
        }
        return bits <= 0xffffffffULL ? format::uint32 : format::uint64;
    }
    auto const value = static_cast<std::int64_t>(bits);
    if (value >= -32) {
        return format::negative_fixint;
    }
    if (value >= -128) {
        return format::int8;
    }
    if (value >= -32768) {
        return format::int16;
    }
    return value >= -2147483648LL ? format::int32 : format::int64;
}

/** Write the header of a string, binary value, extension, array or map. */
constexpr std::size_t make_head(std::array<std::byte, 6>& head, format f, std::uint64_t size,
                                std::int8_t type) noexcept {
    auto const& t = detail::traits(f);
    auto const n = head_size(f);
    auto marker = t.marker;
    if (f == format::fixstr || f == format::fixarray || f == format::fixmap) {
        marker = static_cast<std::uint8_t>(marker | size);
    }
    head[0] = static_cast<std::byte>(marker);
    if (t.length_bytes != 0u) {
        detail::store_be(head.data() + 1, size, t.length_bytes);
    }
    if (t.kind == kind::ext) {
        head[n - 1] = static_cast<std::byte>(static_cast<std::uint8_t>(type));
    }
    return n;
}

/** Select the smallest extension format for the payload size. */
[[nodiscard]] constexpr format minimal_ext(std::uint64_t size) noexcept {
    switch (size) {
        case 1: return format::fixext1;
        case 2: return format::fixext2;
        case 4: return format::fixext4;
        case 8: return format::fixext8;
        case 16: return format::fixext16;
        default: break;
    }
    if (size <= 0xff) {
        return format::ext8;
    }
    return size <= 0xffff ? format::ext16 : format::ext32;
}

/** Choose the shortest size header allowed by the compatibility policy. */
[[nodiscard]] constexpr format minimal_sized(kind k, std::uint64_t size,
                                             bool compatibility) noexcept {
    switch (k) {
        case kind::str:
            if (size <= 31) {
                return format::fixstr;
            }
            if (size <= 0xff && !compatibility) {
                return format::str8;
            }
            return size <= 0xffff ? format::str16 : format::str32;
        case kind::bin:
            if (size <= 0xff) {
                return format::bin8;
            }
            return size <= 0xffff ? format::bin16 : format::bin32;
        case kind::ext: return minimal_ext(size);
        case kind::array:
            if (size <= 15) {
                return format::fixarray;
            }
            return size <= 0xffff ? format::array16 : format::array32;
        default:
            if (size <= 15) {
                return format::fixmap;
            }
            return size <= 0xffff ? format::map16 : format::map32;
    }
}

/** Encode a complete scalar, including integers whose value is in the marker. */
constexpr std::size_t scalar_head(std::array<std::byte, 9>& head, format f,
                                  std::uint64_t bits) noexcept {
    auto const n = head_size(f);
    if (f == format::positive_fixint || f == format::negative_fixint) {
        head[0] = static_cast<std::byte>(bits & 0xffu);
    } else {
        head[0] = static_cast<std::byte>(detail::traits(f).marker);
    }
    detail::store_be(head.data() + 1, bits, n - 1);
    return n;
}

}  // namespace detail

/** Write MessagePack through a sink, validating every operation.

    One encoder writes one root. Validation and bounded sink capacity
    checks precede publication. An external sink can accept a header and
    refuse a later payload. bytes_written() counts each accepted span.
    The first failure is kept until reset().
    Containers declare their count up front and are closed explicitly:
    end_array() and end_map() write nothing but check that exactly the
    declared number of members (two values per pair) was written. A map key
    is any value written at an even position of the map.

    By default every value takes its smallest format, a non-negative
    integer preferring the uint family; an overload taking a format writes
    exactly that format when it can hold the value. float32() and float64()
    keep their width; floating(double) picks the smaller exact width. Under
    encoding_profile::deterministic, only minimal integer, str, bin, ext,
    array and map formats are accepted (a float keeps the width the caller
    chose) and the keys of every map must strictly increase by their
    encoded bytes.

    The encoder holds its sink as Wire's sinks are meant to be held: a
    handle such as append_sink or wire::packet_sink is copied in, so the
    encoder can be moved and returned by value; a reference type such as
    `span_sink&` binds a sink the caller keeps alive and inspects. Class
    template argument deduction selects a reference for an lvalue sink and
    a value for an rvalue one. A sink failure is reported with the sink's
    own error code. Str, bin and ext payloads reach a borrowing sink through
    write_borrowed, so the caller keeps them alive until the sink has
    delivered them. write_event() copies transient event data during the call.
    @tparam Sink A webcpp::wire::byte_sink type, or a reference to one.
*/
template <class Sink>
    requires byte_sink<Sink>
class encoder {
    template <class Encoder>
    friend struct adapters::event_writer;

    using code = boost::system::error_code;
    using status = boost::system::result<void>;

    struct frame {
        std::uint64_t remaining{};
        std::size_t mark{};
        std::size_t key_begin{};
        std::size_t previous_begin{};
        std::size_t previous_end{};
        bool map{};
        bool in_key{};
        bool has_previous{};
    };

    Sink sink_;
    encode_options options_;
    boost::container::small_vector<frame, 16> frames_{};
    // Keys retained in memory of the resource. The vector is created with the first key byte to
    // retain: the debug MSVC STL allocates bookkeeping through a standard container's allocator
    // whenever one is constructed or moved, so an encoder that retains no key, or keeps its keys
    // in a workspace, holds no container.
    std::pmr::memory_resource* resource_{};
    std::optional<std::pmr::vector<std::byte>> owned_keys_{};
    buffer fixed_keys_{};
    bool use_fixed_keys_{};
    std::size_t key_size_{};
    std::size_t capturing_{};
    std::size_t written_{};
    std::uint32_t pending_{};
    std::uint32_t payload_size_{};
    detail::utf8_stream utf8_{};
    format payload_format_{};
    std::int8_t payload_type_{};
    bool pending_text_{};
    code error_{};
    bool started_{};
    bool complete_{};

    status reject(errc why) {
        if (!error_) {
            error_ = make_error_code(why);
        }
        return error_;
    }

    [[nodiscard]] bool deterministic() const noexcept {
        return options_.profile == encoding_profile::deterministic;
    }

    [[nodiscard]] std::byte* keys() noexcept {
        if (use_fixed_keys_) {
            return fixed_keys_.data();
        }
        return owned_keys_ ? owned_keys_->data() : nullptr;
    }

    // Whether a value may start here, without changing any state.
    [[nodiscard]] errc admissible() const noexcept {
        if (pending_ != 0u) {
            return errc::invalid_state;
        }
        if (frames_.empty()) {
            return started_ ? errc::trailing_data : errc::success;
        }
        if (frames_.back().remaining == 0) {
            return errc::count_mismatch;
        }
        return errc::success;
    }

    // Count the value in its parent; under the deterministic profile a key
    // starts being retained.
    void start_item() noexcept {
        if (frames_.empty()) {
            started_ = true;
            return;
        }
        auto& parent = frames_.back();
        if (parent.map && deterministic() && parent.remaining % 2 == 0) {
            parent.in_key = true;
            parent.key_begin = key_size_;
            ++capturing_;
        }
        --parent.remaining;
    }

    // The value that started last in the innermost container is complete.
    status finish_item() {
        if (frames_.empty()) {
            complete_ = true;
            return {};
        }
        auto& parent = frames_.back();
        if (!parent.in_key) {
            return {};
        }
        parent.in_key = false;
        --capturing_;
        auto const length = key_size_ - parent.key_begin;
        if (parent.has_previous) {
            auto const previous_length = parent.previous_end - parent.previous_begin;
            auto const common = (std::min)(previous_length, length);
            auto order = common ? std::memcmp(keys() + parent.previous_begin,
                                              keys() + parent.key_begin, common)
                                : 0;
            if (order == 0 && previous_length != length) {
                order = previous_length < length ? -1 : 1;
            }
            if (order >= 0) {
                return reject(order == 0 ? errc::duplicate_key : errc::unordered_keys);
            }
        }
        if (capturing_ == 0) {
            // Retain only this key of this map: move it over the previous one.
            if (length && parent.key_begin != parent.mark) {
                std::memmove(keys() + parent.mark, keys() + parent.key_begin, length);
            }
            parent.previous_begin = parent.mark;
            key_size_ = parent.mark + length;
        } else {
            parent.previous_begin = parent.key_begin;
        }
        parent.previous_end = key_size_;
        parent.has_previous = true;
        return {};
    }

    // Make room to retain n more bytes of the key being captured.
    status reserve_key(std::size_t n) {
        if (n > options_.max_key_bytes - key_size_) {
            return reject(errc::output_limit_exceeded);
        }
        if (use_fixed_keys_) {
            if (n > fixed_keys_.size() - key_size_) {
                return reject(errc::workspace_exhausted);
            }
        } else if (!owned_keys_ || key_size_ + n > owned_keys_->size()) {
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
            try {
#endif
                if (!owned_keys_) {
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
                    detail::probe_proxy(resource_);
#endif
                    owned_keys_.emplace(resource_);
                }
                owned_keys_->resize(key_size_ + n);
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
            } catch (std::bad_alloc const&) {
                return reject(errc::allocation_failure);
            }
#endif
        }
        return {};
    }

    // Write a head, then an optional payload, to the sink; the first failure stays.
    status write_token(byte_view head, byte_view payload, bool borrow) {
        code ec;
        if (!head.empty() && !payload.empty()) {
            wire::check_capacity(sink_, head.size() + payload.size(), ec);
            if (ec) {
                return fail(ec);
            }
        }
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        try {
#endif
            if (!head.empty()) {
                sink_.write(head, ec);
                if (ec) {
                    return fail(ec);
                }
                // A refused payload cannot roll back a head already accepted by the sink.
                written_ += head.size();
            }
            if (!payload.empty()) {
                if constexpr (wire::borrowing_sink<Sink>) {
                    if (borrow) {
                        sink_.write_borrowed(payload, ec);
                    } else {
                        sink_.write(payload, ec);
                    }
                } else {
                    sink_.write(payload, ec);
                }
            }
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return reject(errc::allocation_failure);
        }
#endif
        if (ec) {
            return fail(ec);
        }
        written_ += payload.size();
        return {};
    }

    // Validate the bytes of this call before publishing them. Previous
    // fragments of a key or container remain committed on later failure.
    status prepare(byte_view head, byte_view payload, bool finishes) {
        auto const available = options_.max_output_bytes - written_;
        if (head.size() > available || payload.size() > available - head.size()) {
            return reject(errc::output_limit_exceeded);
        }
        if (capturing_ != 0u) {
            auto const n = head.size() + payload.size();
            if (auto const s = reserve_key(n); !s) {
                return s;
            }
            if (!head.empty()) {
                std::memcpy(keys() + key_size_, head.data(), head.size());
            }
            if (!payload.empty()) {
                std::memcpy(keys() + key_size_ + head.size(), payload.data(), payload.size());
            }
            key_size_ += n;
            if (finishes) {
                if (auto const s = finish_item(); !s) {
                    return s;
                }
            }
        }
        return {};
    }

    status emit(byte_view head, byte_view payload = {}, bool borrow = false, bool finishes = true) {
        if (auto const s = prepare(head, payload, finishes); !s) {
            return s;
        }
        if (auto const s = write_token(head, payload, borrow); !s) {
            return s;
        }
        if (finishes && frames_.empty()) {
            complete_ = true;
        }
        return {};
    }

    status put_payload(byte_view part, bool borrow) {
        if (error_) {
            return error_;
        }
        if (pending_ == 0u) {
            return reject(errc::invalid_state);
        }
        if (part.size() > pending_) {
            return reject(errc::count_mismatch);
        }
        auto const last = part.size() == pending_;
        if (pending_text_ && (!utf8_.feed(part) || (last && !utf8_.finish()))) {
            return reject(errc::invalid_utf8);
        }
        if (auto const s = emit({}, part, borrow, last); !s) {
            return s;
        }
        pending_ -= static_cast<std::uint32_t>(part.size());
        return {};
    }

    status put_integer(std::uint64_t bits, format f) {
        if (auto const why = admissible(); why != errc::success) {
            return reject(why);
        }
        start_item();
        std::array<std::byte, 9> head{};
        auto const n = detail::scalar_head(head, f, bits);
        return emit(byte_view(head.data(), n));
    }

    status checked_integer(bool negative, std::uint64_t bits, format f) {
        if (error_) {
            return error_;
        }
        if (!detail::holds_integer(f, negative, bits)) {
            return reject(errc::invalid_width);
        }
        if (deterministic() && f != detail::minimal_integer(negative, bits)) {
            return reject(errc::invalid_width);
        }
        return put_integer(bits, f);
    }

    status put_simple(format f, std::uint64_t bits) {
        if (error_) {
            return error_;
        }
        if (auto const why = admissible(); why != errc::success) {
            return reject(why);
        }
        start_item();
        std::array<std::byte, 9> head{};
        auto const n = detail::scalar_head(head, f, bits);
        return emit(byte_view(head.data(), n));
    }

    // The kind of a str, bin or ext event.
    [[nodiscard]] static kind payload_kind(event_kind k) noexcept {
        if (k == event_kind::str) {
            return kind::str;
        }
        return k == event_kind::bin ? kind::bin : kind::ext;
    }

    // Check a requested format for a sized value; errc::success when it is usable.
    [[nodiscard]] errc check_sized(kind k, format f, std::uint64_t size) const noexcept {
        if (size > 0xffffffffULL) {
            return errc::length_overflow;
        }
        if (k == kind::bin && options_.compatibility) {
            return errc::unsupported_value;
        }
        auto const& t = detail::traits(f);
        if (t.kind != k) {
            return errc::invalid_width;
        }
        bool const fixed_ext = k == kind::ext && t.length_bytes == 0;
        if (fixed_ext ? size != t.capacity : size > t.capacity) {
            return errc::invalid_width;
        }
        if (options_.compatibility && f == format::str8) {
            return errc::invalid_width;
        }
        if (deterministic() && f != detail::minimal_sized(k, size, options_.compatibility)) {
            return errc::invalid_width;
        }
        return errc::success;
    }

    status open_container(kind k, std::uint64_t size, byte_view opening) {
        if (auto const s = prepare(opening, {}, false); !s) {
            return s;
        }
        code ec;
        wire::check_capacity(sink_, opening.size(), ec);
        if (ec) {
            return fail(ec);
        }
        frame opened{};
        opened.mark = key_size_;
        opened.remaining = k == kind::map ? 2 * size : size;
        opened.map = k == kind::map;
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        try {
#endif
            frames_.push_back(opened);
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return reject(errc::allocation_failure);
        }
#endif
        if (auto const s = write_token(opening, {}, false); !s) {
            frames_.pop_back();
            return s;
        }
        return {};
    }

    status write_payload_event(event const& e) {
        if (e.fragment_offset > e.size) {
            return reject(errc::count_mismatch);
        }
        auto const left = e.size - e.fragment_offset;
        if (e.data.size() > left || e.partial != (e.data.size() < left)) {
            return reject(errc::count_mismatch);
        }
        // A parser may reuse its scratch as soon as the callback returns.
        if (e.fragment_offset == 0) {
            return put_sized(payload_kind(e.kind), e.format, e.size, e.ext_type, e.data, !e.partial,
                             false);
        }
        if (pending_ == 0u) {
            return reject(errc::invalid_state);
        }
        if (payload_size_ != e.size || pending_ != left) {
            return reject(errc::count_mismatch);
        }
        if (e.format != payload_format_ ||
            payload_kind(e.kind) != detail::traits(payload_format_).kind ||
            (e.kind == event_kind::ext && e.ext_type != payload_type_)) {
            return reject(errc::invalid_state);
        }
        return put_payload(e.data, false);
    }

    status put_sized(kind k, format f, std::uint64_t size, std::int8_t type, byte_view payload,
                     bool whole, bool borrow = true) {
        if (error_) {
            return error_;
        }
        if (auto const why = check_sized(k, f, size); why != errc::success) {
            return reject(why);
        }
        if (k == kind::ext && type == timestamp_type &&
            options_.timestamps == timestamp_policy::validate) {
            if (!whole) {
                return reject(errc::invalid_argument);
            }
            if (!decode_timestamp(payload)) {
                return reject(errc::invalid_timestamp);
            }
        }
        if (k == kind::str && options_.validate_utf8 && whole && !detail::valid_utf8(payload)) {
            return reject(errc::invalid_utf8);
        }
        if (auto const why = admissible(); why != errc::success) {
            return reject(why);
        }
        if ((k == kind::array || k == kind::map) && frames_.size() >= options_.max_depth) {
            return reject(errc::depth_limit_exceeded);
        }
        start_item();
        std::array<std::byte, 6> head{};
        auto const n = detail::make_head(head, f, size, type);
        if (k == kind::array || k == kind::map) {
            return open_container(k, size, byte_view(head.data(), n));
        }
        if (!whole) {
            if (payload.size() > size) {
                return reject(errc::count_mismatch);
            }
            payload_size_ = static_cast<std::uint32_t>(size);
            payload_format_ = f;
            payload_type_ = type;
            pending_ = static_cast<std::uint32_t>(size - payload.size());
            pending_text_ = k == kind::str && options_.validate_utf8;
            utf8_ = {};
            if (pending_text_ && (!utf8_.feed(payload) || (pending_ == 0u && !utf8_.finish()))) {
                return reject(errc::invalid_utf8);
            }
        }
        return emit(byte_view(head.data(), n), payload, borrow, pending_ == 0u);
    }

    status put_unsized(kind k, std::uint64_t size, std::int8_t type, byte_view payload, bool whole,
                       bool borrow = true) {
        if (error_) {
            return error_;
        }
        if (size > 0xffffffffULL) {
            return reject(errc::length_overflow);
        }
        return put_sized(k, detail::minimal_sized(k, size, options_.compatibility), size, type,
                         payload, whole, borrow);
    }

    status close(bool map) {
        if (error_) {
            return error_;
        }
        if (pending_ || frames_.empty() || frames_.back().map != map) {
            return reject(errc::invalid_state);
        }
        if (frames_.back().remaining != 0) {
            return reject(errc::count_mismatch);
        }
        auto const mark = frames_.back().mark;
        frames_.pop_back();
        if (capturing_ == 0) {
            key_size_ = mark;
        }
        return finish_item();
    }

    void restart() noexcept {
        frames_.clear();
        key_size_ = capturing_ = written_ = 0;
        pending_ = 0;
        pending_text_ = false;
        utf8_ = {};
        error_.clear();
        started_ = complete_ = false;
    }

public:
    /** An encoder that grows retained key storage from a memory resource.
        @param sink The sink handle, or a reference to a sink alive as long as the encoder.
        @param options Profile, policies and budgets.
        @param resource Allocator of the retained keys of the deterministic profile.
    */
    explicit encoder(Sink sink, encode_options const& options = encode_options(),
                     std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : sink_(static_cast<Sink&&>(sink)), options_(options), resource_(resource) {}

    /** An encoder that retains keys only in caller storage.
        @param sink The sink handle, or a reference to a sink alive as long as the encoder.
        @param options Profile, policies and budgets.
        @param workspace Key storage, alive as long as the encoder.
    */
    encoder(Sink sink, encode_options const& options, encoder_workspace workspace)
        : sink_(static_cast<Sink&&>(sink)),
          options_(options),
          fixed_keys_(workspace.keys),
          use_fixed_keys_(true) {}

    /** Encoders are not copied: each owns its validation state. */
    encoder(encoder const&) = delete;

    /** Encoders are not copied. */
    encoder& operator=(encoder const&) = delete;

    /** Transfer an encoder with its sink and state.
        @param other The source, left unusable.
    */
    encoder(encoder&& other) = default;

    /** The sink.
        @return The held handle, or the referenced sink.
    */
    [[nodiscard]] std::remove_reference_t<Sink>& sink() noexcept { return sink_; }

    /** The sink.
        @return The held handle, or the referenced sink.
    */
    [[nodiscard]] std::remove_reference_t<Sink> const& sink() const noexcept { return sink_; }

    /** Forget the root, the progress and the first failure; the sink keeps what it accepted. */
    void reset() noexcept { restart(); }

    /** Start a new root with other options.
        @param options Profile, policies and budgets for the next root.
    */
    void reset(encode_options const& options) noexcept {
        options_ = options;
        restart();
    }

    /** The options in effect.
        @return Profile, policies and budgets.
    */
    [[nodiscard]] encode_options const& options() const noexcept { return options_; }

    /** Write nil.
        @return Success, or the first failure.
    */
    status nil() { return put_simple(format::nil, 0); }

    /** Write true or false.
        @param value The boolean.
        @return Success, or the first failure.
    */
    status boolean(bool value) {
        return put_simple(value ? format::bool_true : format::bool_false, 0);
    }

    /** Write an integer in its smallest format.
        @tparam T Integral type other than bool and character types.
        @param value The integer.
        @return Success, or the first failure.
    */
    template <integer_target T>
    status integer(T value) {
        if (error_) {
            return error_;
        }
        bool const negative = value < 0;
        auto const bits = negative ? static_cast<std::uint64_t>(static_cast<std::int64_t>(value))
                                   : static_cast<std::uint64_t>(value);
        return put_integer(bits, detail::minimal_integer(negative, bits));
    }

    /** Write an integer in a requested format.
        @tparam T Integral type other than bool and character types.
        @param value The integer.
        @param f An int-family format that holds the value.
        @return Success, invalid_width, or the first failure.
    */
    template <integer_target T>
    status integer(T value, format f) {
        bool const negative = value < 0;
        auto const bits = negative ? static_cast<std::uint64_t>(static_cast<std::int64_t>(value))
                                   : static_cast<std::uint64_t>(value);
        return checked_integer(negative, bits, f);
    }

    /** Write a binary32 value with its exact bits.
        @param value The float.
        @return Success, or the first failure.
    */
    status float32(float value) {
        return put_simple(format::float32, std::bit_cast<std::uint32_t>(value));
    }

    /** Write a binary64 value with its exact bits.
        @param value The double.
        @return Success, or the first failure.
    */
    status float64(double value) {
        return put_simple(format::float64, std::bit_cast<std::uint64_t>(value));
    }

    /** Write a double in binary32 when that loses nothing, else in binary64.

        Signed zeroes and infinities narrow; a NaN narrows only when its
        payload fits binary32 bit for bit.
        @param value The double.
        @return Success, or the first failure.
    */
    status floating(double value) {
        std::uint32_t narrow = 0;
        if (detail::narrow_exactly(value, narrow)) {
            return put_simple(format::float32, narrow);
        }
        return put_simple(format::float64, std::bit_cast<std::uint64_t>(value));
    }

    /** Write raw IEEE bits of a given width.
        @param value Width 32 or 64 and the bits.
        @return Success, unsupported_value for another width, invalid_argument
        for bits wider than the width, or the first failure.
    */
    status floating(float_bits value) {
        if (error_) {
            return error_;
        }
        if (value.width != 32 && value.width != 64) {
            return reject(errc::unsupported_value);
        }
        if (value.width == 32 && (value.bits >> 32u) != 0) {
            return reject(errc::invalid_argument);
        }
        return put_simple(value.width == 32 ? format::float32 : format::float64, value.bits);
    }

    /** Write a str in its smallest format.
        @param text Bytes; checked as UTF-8 when the options ask for it.
        @return Success, length_overflow, invalid_utf8, or the first failure.
    */
    status str(std::string_view text) {
        return put_unsized(kind::str, text.size(), 0, as_bytes(text), true);
    }

    /** Write a str in a requested format.
        @param text Bytes.
        @param f A str-family format whose capacity holds the length.
        @return Success, invalid_width, or the first failure.
    */
    status str(std::string_view text, format f) {
        return put_sized(kind::str, f, text.size(), 0, as_bytes(text), true);
    }

    /** Write a bin in its smallest format.
        @param bytes Octets.
        @return Success, unsupported_value in compatibility mode, or the first failure.
    */
    status bin(byte_view bytes) { return put_unsized(kind::bin, bytes.size(), 0, bytes, true); }

    /** Write a bin in a requested format.
        @param bytes Octets.
        @param f A bin-family format whose capacity holds the length.
        @return Success, invalid_width, or the first failure.
    */
    status bin(byte_view bytes, format f) {
        return put_sized(kind::bin, f, bytes.size(), 0, bytes, true);
    }

    /** Write an extension in its smallest format.

        A type -1 extension must hold a valid timestamp unless the options
        select timestamp_policy::opaque.
        @param type Signed type.
        @param data Opaque data, written byte for byte.
        @return Success, invalid_timestamp, or the first failure.
    */
    status ext(std::int8_t type, byte_view data) {
        return put_unsized(kind::ext, data.size(), type, data, true);
    }

    /** Write an extension in a requested format.
        @param type Signed type.
        @param data Opaque data.
        @param f An ext-family format: fixext for exactly its size, ext8 to ext32 up to theirs.
        @return Success, invalid_width, or the first failure.
    */
    status ext(std::int8_t type, byte_view data, format f) {
        return put_sized(kind::ext, f, data.size(), type, data, true);
    }

    /** Write a timestamp extension in its smallest layout.
        @param instant Seconds and nanoseconds below one billion.
        @return Success, invalid_timestamp, or the first failure.
    */
    status timestamp(message_pack::timestamp instant) {
        if (error_) {
            return error_;
        }
        auto const payload = encode_timestamp(instant);
        if (!payload) {
            return reject(errc::invalid_timestamp);
        }
        auto const data = payload->data();
        if (auto const why = admissible(); why != errc::success) {
            return reject(why);
        }
        auto const f = detail::minimal_sized(kind::ext, data.size(), options_.compatibility);
        start_item();
        std::array<std::byte, 6> head{};
        auto const n = detail::make_head(head, f, data.size(), timestamp_type);
        return emit(byte_view(head.data(), n), data);
    }

    /** Start a str whose bytes follow through write_payload().
        @param size Total length.
        @return Success, length_overflow, or the first failure.
    */
    status begin_str(std::uint64_t size) { return put_unsized(kind::str, size, 0, {}, false); }

    /** Start a str in a requested format.
        @param size Total length.
        @param f A str-family format.
        @return Success, invalid_width, or the first failure.
    */
    status begin_str(std::uint64_t size, format f) {
        return put_sized(kind::str, f, size, 0, {}, false);
    }

    /** Start a bin whose bytes follow through write_payload().
        @param size Total length.
        @return Success, length_overflow, or the first failure.
    */
    status begin_bin(std::uint64_t size) { return put_unsized(kind::bin, size, 0, {}, false); }

    /** Start a bin in a requested format.
        @param size Total length.
        @param f A bin-family format.
        @return Success, invalid_width, or the first failure.
    */
    status begin_bin(std::uint64_t size, format f) {
        return put_sized(kind::bin, f, size, 0, {}, false);
    }

    /** Start an extension whose data follows through write_payload().

        A validated timestamp is written whole with ext() or timestamp():
        type -1 here is invalid_argument unless timestamps are opaque.
        @param type Signed type.
        @param size Total data length.
        @return Success, length_overflow, or the first failure.
    */
    status begin_ext(std::int8_t type, std::uint64_t size) {
        return put_unsized(kind::ext, size, type, {}, false);
    }

    /** Start an extension in a requested format.
        @param type Signed type.
        @param size Total data length.
        @param f An ext-family format.
        @return Success, invalid_width, or the first failure.
    */
    status begin_ext(std::int8_t type, std::uint64_t size, format f) {
        return put_sized(kind::ext, f, size, type, {}, false);
    }

    /** Write the next bytes of a started str, bin or ext.
        @param part Bytes; the value completes when its declared length is reached.
        @return Success, count_mismatch beyond the declared length,
        invalid_state without a started value, invalid_utf8, or the first failure.
    */
    status write_payload(byte_view part) { return put_payload(part, true); }

    /** Open an array of a declared element count in its smallest format.
        @param count Elements that must follow before end_array().
        @return Success, length_overflow, depth_limit_exceeded, or the first failure.
    */
    status begin_array(std::uint64_t count) { return put_unsized(kind::array, count, 0, {}, true); }

    /** Open an array in a requested format.
        @param count Elements that must follow.
        @param f An array-family format whose capacity holds the count.
        @return Success, invalid_width, or the first failure.
    */
    status begin_array(std::uint64_t count, format f) {
        return put_sized(kind::array, f, count, 0, {}, true);
    }

    /** Close the innermost array after exactly its declared elements; writes nothing.
        @return Success, count_mismatch, invalid_state, or the first failure.
    */
    status end_array() { return close(false); }

    /** Open a map of a declared pair count in its smallest format.
        @param pairs Pairs that must follow, key then value, before end_map().
        @return Success, length_overflow, depth_limit_exceeded, or the first failure.
    */
    status begin_map(std::uint64_t pairs) { return put_unsized(kind::map, pairs, 0, {}, true); }

    /** Open a map in a requested format.
        @param pairs Pairs that must follow.
        @param f A map-family format whose capacity holds the count.
        @return Success, invalid_width, or the first failure.
    */
    status begin_map(std::uint64_t pairs, format f) {
        return put_sized(kind::map, f, pairs, 0, {}, true);
    }

    /** Close the innermost map after exactly its declared pairs; writes nothing.
        @return Success, count_mismatch, invalid_state, or the first failure.
    */
    status end_map() { return close(true); }

    /** Write a native event with its exact wire format.

        Every event of a cursor or parser can be written back, fragments
        included, which reproduces the original bytes; under the
        deterministic profile a non-minimal format is refused. Continuations
        must preserve the declared length, format, kind and extension type.
        A borrowing sink receives these transient bytes by ordinary write.
        @param e Event whose payload is alive during the call.
        @return Success, or the first failure.
    */
    status write_event(event const& e) {
        switch (e.kind) {
            case event_kind::nil: return nil();
            case event_kind::boolean: return boolean(e.bits != 0);
            case event_kind::integer: return checked_integer(e.negative, e.bits, e.format);
            case event_kind::floating:
                return floating(float_bits{.width = e.width(), .bits = e.bits});
            case event_kind::str:
            case event_kind::bin:
            case event_kind::ext: {
                return write_payload_event(e);
            }
            case event_kind::begin_array: return begin_array(e.size, e.format);
            case event_kind::end_array: return end_array();
            case event_kind::begin_map: return begin_map(e.size, e.format);
            case event_kind::end_map: return end_map();
        }
        return reject(errc::invalid_argument);
    }

    /** Whether one complete root was written without failure.
        @return True after the root's last byte.
    */
    [[nodiscard]] bool done() const noexcept { return complete_ && !error_; }

    /** Check that exactly one complete root was written.
        @return Success, incomplete (kept as the first failure), or the first failure.
    */
    [[nodiscard]] status finish() {
        if (error_) {
            return error_;
        }
        if (!complete_) {
            return reject(errc::incomplete);
        }
        return {};
    }

    /** Stop the encoder with a failure found outside it, such as by a mapping.

        The failure is kept like one the encoder found itself: later
        operations return it until reset(). An earlier failure wins.
        @param ec The reason; an empty code selects invalid_argument.
        @return The first failure.
    */
    status fail(code ec) {
        if (!error_) {
            error_ = ec ? ec : make_error_code(errc::invalid_argument);
        }
        return error_;
    }

    /** The first failure.
        @return The kept error, or success.
    */
    [[nodiscard]] code error() const noexcept { return error_; }

    /** Bytes of this root accepted by the sink.

        A head accepted before a payload refusal remains in the count.
        @return The count since construction or reset().
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return written_; }

    /** Open containers.
        @return The nesting depth.
    */
    [[nodiscard]] std::size_t depth() const noexcept { return frames_.size(); }
};

/** An lvalue sink is referenced: the caller keeps it alive and inspects it.
    @tparam S Sink type.
*/
template <class S>
encoder(S&) -> encoder<S&>;

/** An lvalue sink is referenced, with options.
    @tparam S Sink type.
*/
template <class S>
encoder(S&, encode_options const&) -> encoder<S&>;

/** An lvalue sink is referenced, with options and a memory resource.
    @tparam S Sink type.
*/
template <class S>
encoder(S&, encode_options const&, std::pmr::memory_resource*) -> encoder<S&>;

/** An lvalue sink is referenced, with options and key storage.
    @tparam S Sink type.
*/
template <class S>
encoder(S&, encode_options const&, encoder_workspace) -> encoder<S&>;

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_ENCODER_HPP
