// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_DETAIL_MACHINE_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_DETAIL_MACHINE_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/message_pack/error.hpp>
#include <webcpp/data_formats/message_pack/events.hpp>
#include <webcpp/data_formats/message_pack/options.hpp>
#include <webcpp/data_formats/message_pack/timestamp.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <boost/container/small_vector.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>

namespace webcpp::data_formats::message_pack {

namespace detail {
class machine;
class frame_stack;
}  // namespace detail

/** One slot of nesting storage per simultaneously open array or map.

    The recognizer initializes every slot before use; its contents are
    private. Sixteen bytes per slot on every target.
*/
class parser_frame {
    friend class detail::machine;
    friend class detail::frame_stack;

    std::uint64_t remaining_{};
    std::uint32_t count_{};
    message_pack::format format_{};
    position where_{};
    bool map_{};

public:
    /** An unused slot. */
    parser_frame() = default;
};

/** Caller storage for nesting, disjoint from the input.

    A reader given a workspace never allocates frames: nesting deeper than
    the span is workspace_exhausted. Keep the span alive as long as the
    reader that uses it.
*/
struct parser_workspace {
    /** One slot per simultaneously open container. */
    std::span<parser_frame> frames{};
};

namespace detail {

/** What one step of the recognizer produced. */
enum class outcome : std::uint8_t {
    /** One event is available through machine::current(). */
    event,
    /** Every byte of the input was used; more is needed. */
    need_input,
    /** The root was already complete; nothing was consumed. */
    complete,
    /** The input is malformed or exceeds a budget; the failure is sticky. */
    failed,
};

/** The result of one step. */
struct step {
    /** What happened. */
    outcome what{};
    /** Bytes taken from the input of this step. */
    std::size_t consumed{};
    /** The delivered event is the last one of the root. */
    bool completes_root{};
};

/** Nesting storage: caller slots, or sixteen inline slots that grow up to the depth budget. */
class frame_stack {
    std::span<parser_frame> fixed_{};
    boost::container::small_vector<parser_frame, 16> owned_{};
    std::size_t size_{};
    bool use_fixed_{};

public:
    /** Grow inline storage on demand. */
    frame_stack() = default;

    /** Use only caller slots.
        @param work Caller storage.
    */
    explicit frame_stack(parser_workspace work) noexcept : fixed_(work.frames), use_fixed_(true) {}

    /** Open containers. */
    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    /** Whether no container is open. */
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    /** The innermost open container. */
    [[nodiscard]] parser_frame& top() noexcept {
        return use_fixed_ ? fixed_[size_ - 1] : owned_[size_ - 1];
    }

    /** Open a container.
        @param f Its state.
        @return success, workspace_exhausted or allocation_failure.
    */
    errc push(parser_frame const& f) {
        if (use_fixed_) {
            if (size_ == fixed_.size()) {
                return errc::workspace_exhausted;
            }
            fixed_[size_++] = f;
            return errc::success;
        }
        if (size_ < owned_.size()) {
            owned_[size_++] = f;
            return errc::success;
        }
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        try {
#endif
            owned_.push_back(f);
#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return errc::allocation_failure;
        }
#endif
        ++size_;
        return errc::success;
    }

    /** Close the innermost container. */
    void pop() noexcept { --size_; }

    /** Close every container, keeping capacity. */
    void clear() noexcept { size_ = 0; }
};

/** The single resumable token recognizer of MessagePack.

    Every input path (the push parser, the pull cursor and the view index)
    steps this machine. Each call to next() examines the input from the
    saved state and returns after at most one native event, reporting the
    bytes it consumed. It accepts any fragmentation: a head split across
    calls is kept in sixteen bytes of scratch, a str, bin or ext payload is
    delivered in fragments as it arrives, and a type -1 extension that must
    be validated as a timestamp (at most twelve bytes) is delivered whole.
    Counts precede payloads, so every budget is checked with overflow-safe
    arithmetic from the head alone, before anything is delivered for the
    value. When the input is final, a declared length or count that cannot
    fit the remaining bytes fails at once. The machine never scans payload
    bytes and never reads beyond a declared length. Ends of arrays and maps
    are synthesized events that consume no byte.
*/
class machine {
    enum class state : std::uint8_t { value, head, payload, stamp, complete, failed };

    parse_options options_;
    frame_stack frames_;
    event event_{};
    std::array<std::byte, 16> scratch_{};
    std::size_t scratch_size_{};
    std::size_t scratch_need_{};
    std::size_t base_{};
    std::size_t total_{};
    std::size_t token_{};
    std::size_t items_{};
    std::size_t error_offset_{};
    std::uint32_t payload_size_{};
    std::uint32_t delivered_{};
    message_pack::format format_{};
    state state_ = state::value;
    errc error_ = errc::success;

    step fail(errc why, std::size_t at) noexcept {
        state_ = state::failed;
        error_ = why;
        error_offset_ = base_ + at;
        return {.what = outcome::failed, .consumed = 0, .completes_root = false};
    }

    [[nodiscard]] std::size_t room() const noexcept { return options_.max_input_bytes - total_; }

    // The event of a str, bin or ext head.
    [[nodiscard]] static event_kind payload_event(kind k) noexcept {
        if (k == kind::str) {
            return event_kind::str;
        }
        return k == kind::bin ? event_kind::bin : event_kind::ext;
    }

    // Where the next value inside a container goes: an element, a key or a value.
    [[nodiscard]] static message_pack::position position_in(parser_frame const& parent) noexcept {
        if (!parent.map_) {
            return position::element;
        }
        return parent.remaining_ % 2 == 0 ? position::key : position::value;
    }

    bool finish_value() noexcept {
        if (frames_.empty()) {
            state_ = state::complete;
            return true;
        }
        state_ = state::value;
        return false;
    }

    step close_container() noexcept {
        auto const f = frames_.top();
        frames_.pop();
        event_ = event{};
        event_.kind = f.map_ ? event_kind::end_map : event_kind::end_array;
        event_.format = f.format_;
        event_.where = f.where_;
        event_.depth = static_cast<std::uint32_t>(frames_.size());
        event_.size = f.count_;
        event_.offset = base_ + total_;
        bool const done = frames_.empty();
        if (done) {
            state_ = state::complete;
        }
        return {.what = outcome::event, .consumed = 0, .completes_root = done};
    }

    void decode_integer_head(byte_view head) noexcept {
        auto const parts = decode_integer(format_, head);
        event_.kind = event_kind::integer;
        event_.negative = parts.negative;
        event_.bits = parts.bits;
    }

    step begin_payload(byte_view head, byte_view rest, bool final, std::size_t used) {
        auto const& t = traits(format_);
        std::uint64_t length = t.capacity;
        if (t.length_bytes != 0u) {
            length = load_be(head.data() + 1, t.length_bytes);
        } else if (format_ == format::fixstr) {
            length = std::to_integer<std::uint8_t>(head[0]) & 0x1fu;
        }
        auto const k = t.kind;
        event_.kind = payload_event(k);
        if (k == kind::ext) {
            event_.ext_type = static_cast<std::int8_t>(std::to_integer<std::uint8_t>(head.back()));
        }
        if (length > options_.max_payload_bytes) {
            return fail(errc::payload_limit_exceeded, token_);
        }
        if (length > room()) {
            return fail(errc::input_limit_exceeded, token_);
        }
        bool const stamp = k == kind::ext && event_.ext_type == timestamp_type &&
                           options_.timestamps == timestamp_policy::validate;
        if (stamp && length != 4 && length != 8 && length != 12) {
            return fail(errc::invalid_timestamp, token_);
        }
        event_.size = static_cast<std::uint32_t>(length);
        payload_size_ = static_cast<std::uint32_t>(length);
        delivered_ = 0;
        if (length <= rest.size()) {
            auto const data = rest.first(static_cast<std::size_t>(length));
            if (stamp && !decode_timestamp(data)) {
                return fail(errc::invalid_timestamp, token_);
            }
            event_.data = data;
            total_ += data.size();
            bool const done = finish_value();
            return {.what = outcome::event, .consumed = used + data.size(), .completes_root = done};
        }
        if (final) {
            return fail(errc::incomplete, token_);
        }
        if (stamp) {
            std::memcpy(scratch_.data(), rest.data(), rest.size());
            scratch_size_ = rest.size();
            scratch_need_ = static_cast<std::size_t>(length);
            total_ += rest.size();
            state_ = state::stamp;
            return {
                .what = outcome::need_input,
                .consumed = used + rest.size(),
                .completes_root = false,
            };
        }
        state_ = state::payload;
        if (rest.empty()) {
            return {.what = outcome::need_input, .consumed = used, .completes_root = false};
        }
        event_.data = rest;
        event_.partial = true;
        delivered_ = static_cast<std::uint32_t>(rest.size());
        total_ += rest.size();
        return {.what = outcome::event, .consumed = used + rest.size(), .completes_root = false};
    }

    step open_container(byte_view head, byte_view rest, bool final, std::size_t used) {
        auto const& t = traits(format_);
        std::uint64_t count = std::to_integer<std::uint8_t>(head[0]) & 0x0fu;
        if (t.length_bytes != 0u) {
            count = load_be(head.data() + 1, t.length_bytes);
        }
        bool const map = t.kind == kind::map;
        if (count > (map ? options_.max_map_pairs : options_.max_array_elements)) {
            return fail(errc::element_limit_exceeded, token_);
        }
        if (frames_.size() >= options_.max_depth) {
            return fail(errc::depth_limit_exceeded, token_);
        }
        // Every member takes at least one byte; a map has 2N members, up to 2^33 - 2.
        std::uint64_t const members = map ? 2 * count : count;
        if (members > room()) {
            return fail(errc::input_limit_exceeded, token_);
        }
        if (final && members > rest.size()) {
            return fail(errc::incomplete, token_);
        }
        parser_frame f;
        f.remaining_ = members;
        f.count_ = static_cast<std::uint32_t>(count);
        f.format_ = format_;
        f.where_ = event_.where;
        f.map_ = map;
        if (auto const pushed = frames_.push(f); pushed != errc::success) {
            return fail(pushed, token_);
        }
        event_.kind = map ? event_kind::begin_map : event_kind::begin_array;
        event_.size = static_cast<std::uint32_t>(count);
        state_ = state::value;
        return {.what = outcome::event, .consumed = used, .completes_root = false};
    }

    // The head is complete: account for the value in its parent, then decode it.
    step decode(byte_view head, byte_view rest, bool final, std::size_t used) {
        if (items_ >= options_.max_items) {
            return fail(errc::item_limit_exceeded, token_);
        }
        ++items_;
        event_ = event{};
        event_.format = format_;
        event_.offset = base_ + token_;
        if (frames_.empty()) {
            event_.where = position::root;
        } else {
            auto& parent = frames_.top();
            event_.where = position_in(parent);
            event_.depth = static_cast<std::uint32_t>(frames_.size());
            --parent.remaining_;
        }
        switch (kind_of(format_)) {
            case kind::nil: event_.kind = event_kind::nil; break;
            case kind::boolean:
                event_.kind = event_kind::boolean;
                event_.bits = format_ == format::bool_true ? 1 : 0;
                break;
            case kind::integer: decode_integer_head(head); break;
            case kind::floating:
                event_.kind = event_kind::floating;
                event_.bits = load_be(head.data() + 1, head.size() - 1);
                break;
            case kind::str:
            case kind::bin:
            case kind::ext: return begin_payload(head, rest, final, used);
            case kind::array:
            case kind::map: return open_container(head, rest, final, used);
        }
        bool const done = finish_value();
        return {.what = outcome::event, .consumed = used, .completes_root = done};
    }

    step begin_value(byte_view in, bool final) {
        if (!frames_.empty() && frames_.top().remaining_ == 0) {
            return close_container();
        }
        if (in.empty()) {
            if (final) {
                return fail(errc::incomplete, total_);
            }
            return {.what = outcome::need_input, .consumed = 0, .completes_root = false};
        }
        token_ = total_;
        auto const marker = std::to_integer<std::uint8_t>(in[0]);
        auto const f = marker_table[marker];
        if (f == 0xff) {
            return fail(errc::reserved_marker, token_);
        }
        format_ = static_cast<message_pack::format>(f);
        auto const head = head_size(format_);
        if (head > room()) {
            return fail(errc::input_limit_exceeded, token_);
        }
        if (in.size() >= head) {
            total_ += head;
            return decode(in.first(head), in.subspan(head), final, head);
        }
        if (final) {
            return fail(errc::incomplete, token_);
        }
        std::memcpy(scratch_.data(), in.data(), in.size());
        scratch_size_ = in.size();
        scratch_need_ = head;
        total_ += in.size();
        state_ = state::head;
        return {.what = outcome::need_input, .consumed = in.size(), .completes_root = false};
    }

    step continue_head(byte_view in, bool final) {
        auto const n = (std::min)(scratch_need_ - scratch_size_, in.size());
        if (n != 0u) {
            std::memcpy(scratch_.data() + scratch_size_, in.data(), n);
        }
        scratch_size_ += n;
        total_ += n;
        if (scratch_size_ < scratch_need_) {
            if (final) {
                return fail(errc::incomplete, token_);
            }
            return {.what = outcome::need_input, .consumed = n, .completes_root = false};
        }
        // A timestamp may reuse the scratch for its payload: decode from a copy.
        std::array<std::byte, 9> head{};
        std::memcpy(head.data(), scratch_.data(), scratch_need_);
        state_ = state::value;
        return decode(byte_view(head.data(), scratch_need_), in.subspan(n), final, n);
    }

    step continue_payload(byte_view in, bool final) {
        auto const left = static_cast<std::size_t>(payload_size_ - delivered_);
        if (final && in.size() < left) {
            return fail(errc::incomplete, token_);
        }
        if (in.empty()) {
            return {.what = outcome::need_input, .consumed = 0, .completes_root = false};
        }
        auto const n = (std::min)(left, in.size());
        event_.data = in.first(n);
        event_.fragment_offset = delivered_;
        event_.partial = n < left;
        delivered_ += static_cast<std::uint32_t>(n);
        total_ += n;
        bool const done = n == left && finish_value();
        return {.what = outcome::event, .consumed = n, .completes_root = done};
    }

    step continue_stamp(byte_view in, bool final) {
        auto const n = (std::min)(scratch_need_ - scratch_size_, in.size());
        if (n != 0u) {
            std::memcpy(scratch_.data() + scratch_size_, in.data(), n);
        }
        scratch_size_ += n;
        total_ += n;
        if (scratch_size_ < scratch_need_) {
            if (final) {
                return fail(errc::incomplete, token_);
            }
            return {.what = outcome::need_input, .consumed = n, .completes_root = false};
        }
        auto const data = byte_view(scratch_.data(), scratch_need_);
        if (!decode_timestamp(data)) {
            return fail(errc::invalid_timestamp, token_);
        }
        event_.data = data;
        bool const done = finish_value();
        return {.what = outcome::event, .consumed = n, .completes_root = done};
    }

public:
    /** A recognizer that grows its nesting storage up to the depth budget.
        @param options Budgets and policies.
    */
    explicit machine(parse_options const& options) noexcept : options_(options) {}

    /** A recognizer that uses only caller nesting storage.
        @param options Budgets and policies.
        @param work Caller frames kept alive as long as the machine.
    */
    machine(parse_options const& options, parser_workspace work) noexcept
        : options_(options), frames_(work) {}

    /** Start a new root.
        @param base Absolute offset of the root's first byte, added to every
        reported offset.
    */
    void reset(std::size_t base = 0) noexcept {
        frames_.clear();
        event_ = event{};
        scratch_size_ = scratch_need_ = 0;
        base_ = base;
        total_ = token_ = items_ = error_offset_ = 0;
        payload_size_ = delivered_ = 0;
        state_ = state::value;
        error_ = errc::success;
    }

    /** Examine input from the saved state, stopping after at most one event.
        @param in Unconsumed input; after an event or need_input the caller
        passes the bytes that follow the consumed ones.
        @param final No byte follows `in`: truncation is an error.
        @return What happened and how many bytes were consumed.
    */
    step next(byte_view in, bool final) {
        switch (state_) {
            case state::value: return begin_value(in, final);
            case state::head: return continue_head(in, final);
            case state::payload: return continue_payload(in, final);
            case state::stamp: return continue_stamp(in, final);
            case state::complete:
                return {.what = outcome::complete, .consumed = 0, .completes_root = false};
            case state::failed: break;
        }
        return {.what = outcome::failed, .consumed = 0, .completes_root = false};
    }

    /** The last event; valid until the next step and while its payload source lives.
        @return The event.
    */
    [[nodiscard]] event const& current() const noexcept { return event_; }

    /** The sticky failure.
        @return errc::success unless a step failed.
    */
    [[nodiscard]] errc error() const noexcept { return error_; }

    /** Absolute offset of the failure.
        @return The first byte of the failing token, or the end of input.
    */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Absolute offset of the next unconsumed byte.
        @return Root base plus bytes consumed in the root.
    */
    [[nodiscard]] std::size_t position() const noexcept { return base_ + total_; }

    /** Open containers.
        @return Current nesting depth.
    */
    [[nodiscard]] std::size_t depth() const noexcept { return frames_.size(); }

    /** Whether the machine waits for the first byte of a root.
        @return True before the first byte of a root is consumed.
    */
    [[nodiscard]] bool at_root_start() const noexcept {
        return state_ == state::value && total_ == 0;
    }

    /** Whether the root is complete.
        @return True after the root's last event.
    */
    [[nodiscard]] bool complete() const noexcept { return state_ == state::complete; }
};

}  // namespace detail

}  // namespace webcpp::data_formats::message_pack

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_DETAIL_MACHINE_HPP
