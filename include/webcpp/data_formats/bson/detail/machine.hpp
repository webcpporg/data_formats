// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_DETAIL_MACHINE_HPP
#define WEBCPP_DATA_FORMATS_BSON_DETAIL_MACHINE_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/detail/stack.hpp>
#include <webcpp/data_formats/bson/detail/utf8.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/events.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/charconv/to_chars.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory_resource>
#include <optional>

namespace webcpp::data_formats::bson::detail {

/** What one step of the machine produced. */
enum class step_status : std::uint8_t {
    /** An event is ready in the output argument. */
    event,
    /** Every given byte was examined and more input is needed. */
    need_more,
    /** The root document is complete; no byte was consumed. */
    done,
    /** The input is malformed or exceeds a limit; see error(). */
    failed,
};

/** Bytes consumed by one step and what it produced. */
struct step_result {
    /** Bytes of the given input consumed by this step. */
    std::size_t consumed{};
    /** What the step produced. */
    step_status status{};
};

/** The one resumable BSON token recognizer behind every reader.

    `step` examines input from the saved state and returns after at most one
    event. It accepts every fragmentation, including splits inside lengths,
    type bytes, keys and fixed-width values (gathered in a 16-byte scratch).
    Every length is validated against its bound before anything inside it
    is read: a document must fit its parent (or the end of the input once the
    input is final), a value must end before its document's terminator, and
    no read ever crosses a declared boundary or scans payload for delimiters.
    Nesting is an explicit stack bounded by limits::max_depth.

    `final` says that no bytes follow the given input; from then on a root
    that declares more bytes than remain is document_overrun at once, so a
    stable buffer is fully bounded before its first event.
*/
class machine {
public:
    /** Bytes of one gathered fixed-width field at most. */
    static constexpr std::size_t scratch_size = 16;

private:
    enum class phase : std::uint8_t {
        root,
        element,
        key,
        array_key,
        value,
        fixed,
        container_length,
        string_length,
        string_payload,
        binary_header,
        binary_old,
        binary_payload,
        cstring,
        code_with_scope_length,
        code_with_scope_end,
        done,
        failed,
    };

    enum class part : std::uint8_t {
        plain,
        db_pointer_namespace,
        db_pointer_id,
        code,
        scope,
        regex_pattern,
        regex_options,
    };

    enum class frame_kind : std::uint8_t { document, array, code_with_scope };

    struct frame {
        std::size_t start;
        std::size_t end;
        std::size_t count;
        std::size_t element;
        frame_kind kind;
        element_type type;
    };

    parse_options options_;
    small_stack<frame, 16> frames_;
    std::array<std::byte, scratch_size> scratch_{};
    std::array<char, 24> digits_{};
    utf8_validator utf8_;
    std::optional<std::size_t> input_end_;
    std::size_t pos_{};
    std::size_t origin_{};
    std::size_t element_{};
    std::size_t value_{};
    std::size_t string_{};
    std::size_t start_{};
    std::size_t length_{};
    std::size_t remaining_{};
    std::size_t delivered_{};
    std::size_t total_elements_{};
    std::size_t matched_{};
    std::size_t error_offset_{};
    std::int32_t outer_{};
    std::uint8_t need_{};
    std::uint8_t have_{};
    std::uint8_t digit_count_{};
    std::uint8_t subtype_{};
    std::uint8_t previous_option_{};
    element_type type_{element_type::document};
    phase phase_{phase::root};
    part part_{part::plain};
    errc error_{};

    static std::uint8_t byte_at(byte_view in, std::size_t at) noexcept {
        return static_cast<std::uint8_t>(in[at]);
    }

    void advance(std::size_t& at, std::size_t n) noexcept {
        at += n;
        pos_ += n;
    }

    /** Collect n bytes, which may arrive in pieces; null until complete. */
    std::byte const* gather(byte_view in, std::size_t& at, std::size_t n) noexcept {
        auto const avail = in.size() - at;
        if (have_ == 0 && avail >= n) {
            auto const* p = in.data() + at;
            advance(at, n);
            return p;
        }
        auto const k = (std::min)(n - have_, avail);
        if (k != 0u) {
            std::memcpy(scratch_.data() + have_, in.data() + at, k);
        }
        have_ = static_cast<std::uint8_t>(have_ + k);
        advance(at, k);
        if (have_ < n) {
            return nullptr;
        }
        have_ = 0;
        return scratch_.data();
    }

    step_result fail(errc code, std::size_t offset, std::size_t at) noexcept {
        phase_ = phase::failed;
        error_ = code;
        error_offset_ = offset;
        return {.consumed = at, .status = step_status::failed};
    }

    /** The input ran out inside the root. */
    step_result starve(std::size_t at, bool final) noexcept {
        if (final) {
            return fail(errc::document_overrun, frames_.empty() ? origin_ : frames_[0].start, at);
        }
        return {.consumed = at, .status = step_status::need_more};
    }

    /** The exclusive bound of the current value: the terminator of the
        enclosing document, or the end of the enclosing code with scope. */
    [[nodiscard]] std::size_t value_limit() const noexcept {
        auto const& f = frames_.top();
        return f.kind == frame_kind::code_with_scope ? f.end : f.end - 1;
    }

    [[nodiscard]] event make(event_kind kind) const noexcept {
        event e;
        e.kind = kind;
        e.type = type_;
        e.element = element_;
        e.offset = value_;
        e.depth = static_cast<std::uint32_t>(frames_.size());
        return e;
    }

    void prepare_index(std::size_t index) noexcept {
        auto const r =
            boost::charconv::to_chars(digits_.data(), digits_.data() + digits_.size(), index);
        digit_count_ = static_cast<std::uint8_t>(r.ptr - digits_.data());
        matched_ = 0;
    }

    void start_text() noexcept {
        delivered_ = 0;
        utf8_.reset();
    }

    step_result read_root(byte_view in, std::size_t& at, bool final, event& out) {
        if (have_ == 0) {
            origin_ = element_ = value_ = pos_;
        }
        auto const* p = gather(in, at, 4);
        if (p == nullptr) {
            if (final) {
                return fail(errc::incomplete_document, origin_, at);
            }
            return {.consumed = at, .status = step_status::need_more};
        }
        auto const declared = load_i32(p);
        if (declared < 0) {
            return fail(errc::negative_length, origin_, at);
        }
        auto const size = static_cast<std::size_t>(declared);
        if (size < 5) {
            return fail(errc::document_too_short, origin_, at);
        }
        if (size > options_.limits.max_document_size) {
            return fail(errc::document_too_large, origin_, at);
        }
        if (input_end_ && size > *input_end_ - origin_) {
            return fail(errc::document_overrun, origin_, at);
        }
        if (options_.limits.max_depth == 0) {
            return fail(errc::depth_limit_exceeded, origin_, at);
        }
        type_ = element_type::document;
        out = make(event_kind::document_begin);
        out.length = size;
        frames_.push(
            {
                .start = origin_,
                .end = origin_ + size,
                .count = 0,
                .element = origin_,
                .kind = frame_kind::document,
                .type = element_type::document,
            },
            options_.limits.max_depth);
        phase_ = phase::element;
        return {.consumed = at, .status = step_status::event};
    }

    /** An element boundary: the terminator of the document, or a type byte. */
    step_result read_element(byte_view in, std::size_t& at, bool final, event& out) {
        if (at == in.size()) {
            return starve(at, final);
        }
        auto& f = frames_.top();
        auto const b = byte_at(in, at);
        if (pos_ == f.end - 1) {
            if (b != 0) {
                return fail(errc::invalid_terminator, pos_, at);
            }
            advance(at, 1);
            auto const closed = frames_.pop();
            out = event{};
            out.kind =
                closed.kind == frame_kind::array ? event_kind::array_end : event_kind::document_end;
            out.type = closed.type;
            out.element = closed.element;
            out.offset = closed.start;
            out.length = closed.end - closed.start;
            out.value = closed.count;
            out.depth = static_cast<std::uint32_t>(frames_.size());
            if (frames_.empty()) {
                phase_ = phase::done;
            } else if (frames_.top().kind == frame_kind::code_with_scope) {
                phase_ = phase::code_with_scope_end;
            } else {
                phase_ = phase::element;
            }
            return {.consumed = at, .status = step_status::event};
        }
        if (b == 0) {
            return fail(errc::unexpected_terminator, pos_, at);
        }
        if (!is_element_type(b)) {
            return fail(errc::unknown_element_type, pos_, at);
        }
        if (f.count >= options_.limits.max_elements ||
            total_elements_ >= options_.limits.max_total_elements) {
            return fail(errc::element_limit_exceeded, pos_, at);
        }
        ++f.count;
        ++total_elements_;
        element_ = pos_;
        type_ = static_cast<element_type>(b);
        advance(at, 1);
        start_text();
        if (f.kind == frame_kind::array) {
            prepare_index(f.count - 1);
            phase_ = phase::array_key;
        } else {
            phase_ = phase::key;
        }
        return {.consumed = at, .status = step_status::need_more};
    }

    step_result read_key(byte_view in, std::size_t& at, bool final, event& out) {
        auto const room = frames_.top().end - 1 - pos_;
        auto const window = (std::min)(room, in.size() - at);
        auto const* base = in.data() + at;
        auto const* zero =
            (window != 0u) ? static_cast<std::byte const*>(std::memchr(base, 0, window)) : nullptr;
        auto const k = (zero != nullptr) ? static_cast<std::size_t>(zero - base) : window;
        if ((zero == nullptr) && window == room) {
            return fail(errc::unterminated_cstring, element_ + 1, at);
        }
        if ((zero == nullptr) && window == 0) {
            return starve(at, final);
        }
        if (k > options_.limits.max_key_size - delivered_) {
            return fail(errc::size_limit_exceeded, element_ + 1, at);
        }
        if (auto bad = utf8_.feed({base, k}, pos_)) {
            return fail(errc::invalid_utf8, *bad, at);
        }
        if ((zero != nullptr) && !utf8_.complete()) {
            return fail(errc::invalid_utf8, utf8_.pending_offset(), at);
        }
        out = make(event_kind::key);
        out.offset = element_ + 1;
        out.data = {base, k};
        out.delivered = delivered_;
        out.partial = (zero == nullptr);
        if (zero != nullptr) {
            out.length = delivered_ + k;
            advance(at, k + 1);
            phase_ = phase::value;
        } else {
            delivered_ += k;
            advance(at, k);
        }
        return {.consumed = at, .status = step_status::event};
    }

    /** An array key: checked against the next index, or skipped when accepted. */
    step_result read_array_key(byte_view in, std::size_t& at, bool final) {
        auto const room = frames_.top().end - 1 - pos_;
        auto const window = (std::min)(room, in.size() - at);
        auto const* base = in.data() + at;
        if (options_.array_keys == array_key_policy::strict) {
            for (std::size_t i = 0; i < window; ++i) {
                auto const b = static_cast<char>(base[i]);
                if (matched_ < digit_count_) {
                    if (b != digits_[matched_]) {
                        return fail(errc::invalid_array_key, element_ + 1, at);
                    }
                    ++matched_;
                    continue;
                }
                if (b != 0) {
                    return fail(errc::invalid_array_key, element_ + 1, at);
                }
                advance(at, i + 1);
                phase_ = phase::value;
                return {.consumed = at, .status = step_status::need_more};
            }
            if (window == room) {
                return fail(errc::unterminated_cstring, element_ + 1, at);
            }
            advance(at, window);
            return starve(at, final);
        }
        auto const* zero =
            (window != 0u) ? static_cast<std::byte const*>(std::memchr(base, 0, window)) : nullptr;
        auto const k = (zero != nullptr) ? static_cast<std::size_t>(zero - base) : window;
        if ((zero == nullptr) && window == room) {
            return fail(errc::unterminated_cstring, element_ + 1, at);
        }
        if (k > options_.limits.max_key_size - delivered_) {
            return fail(errc::size_limit_exceeded, element_ + 1, at);
        }
        if (auto bad = utf8_.feed({base, k}, pos_)) {
            return fail(errc::invalid_utf8, *bad, at);
        }
        delivered_ += k;
        if (zero == nullptr) {
            advance(at, k);
            return starve(at, final);
        }
        if (!utf8_.complete()) {
            return fail(errc::invalid_utf8, utf8_.pending_offset(), at);
        }
        advance(at, k + 1);
        phase_ = phase::value;
        return {.consumed = at, .status = step_status::need_more};
    }

    /** The first byte of a value: check the bound of its fixed header. */
    step_result read_value(std::size_t at, event& out) {
        value_ = pos_;
        auto const limit = value_limit();
        auto const fixed = fixed_size(type_);
        if (fixed == 0) {
            out = make(event_kind::scalar);
            phase_ = phase::element;
            return {.consumed = at, .status = step_status::event};
        }
        auto const header = [&] {
            if (fixed > 0) {
                return static_cast<std::size_t>(fixed);
            }
            switch (type_) {
                case element_type::binary: return std::size_t{5};
                case element_type::regex: return std::size_t{0};
                default: return std::size_t{4};
            }
        }();
        if (header > limit - value_) {
            return fail(errc::element_overrun, value_, at);
        }
        if (fixed > 0) {
            need_ = static_cast<std::uint8_t>(fixed);
            part_ = part::plain;
            phase_ = phase::fixed;
            return {.consumed = at, .status = step_status::need_more};
        }
        switch (type_) {
            case element_type::document:
            case element_type::array:
                start_ = value_;
                part_ = part::plain;
                phase_ = phase::container_length;
                break;
            case element_type::binary: phase_ = phase::binary_header; break;
            case element_type::regex:
                part_ = part::regex_pattern;
                start_ = value_;
                previous_option_ = 0;
                start_text();
                phase_ = phase::cstring;
                break;
            case element_type::javascript_with_scope: phase_ = phase::code_with_scope_length; break;
            case element_type::db_pointer:
                string_ = value_;
                part_ = part::db_pointer_namespace;
                phase_ = phase::string_length;
                break;
            default:
                string_ = value_;
                part_ = part::plain;
                phase_ = phase::string_length;
                break;
        }
        return {.consumed = at, .status = step_status::need_more};
    }

    step_result read_fixed(byte_view in, std::size_t& at, bool final, event& out) {
        auto const* p = gather(in, at, need_);
        if (p == nullptr) {
            return starve(at, final);
        }
        if (part_ == part::db_pointer_id) {
            out = make(event_kind::db_pointer_id);
            out.length = need_;
            out.data = {p, need_};
            part_ = part::plain;
            phase_ = phase::element;
            return {.consumed = at, .status = step_status::event};
        }
        out = make(event_kind::scalar);
        out.length = need_;
        out.data = {p, need_};
        switch (type_) {
            case element_type::boolean:
                if (static_cast<std::uint8_t>(p[0]) > 1) {
                    return fail(errc::invalid_boolean, value_, at);
                }
                out.value = static_cast<std::uint8_t>(p[0]);
                break;
            case element_type::int32:
                out.value = static_cast<std::uint64_t>(static_cast<std::int64_t>(load_i32(p)));
                break;
            case element_type::float64:
            case element_type::datetime:
            case element_type::timestamp:
            case element_type::int64: out.value = load_le<std::uint64_t>(p); break;
            default: break;
        }
        phase_ = phase::element;
        return {.consumed = at, .status = step_status::event};
    }

    /** The length of an embedded document, an array or a scope. */
    step_result read_container(byte_view in, std::size_t& at, bool final, event& out) {
        auto const* p = gather(in, at, 4);
        if (p == nullptr) {
            return starve(at, final);
        }
        auto const declared = load_i32(p);
        if (declared < 0) {
            return fail(errc::negative_length, start_, at);
        }
        auto const size = static_cast<std::size_t>(declared);
        if (size < 5) {
            return fail(errc::document_too_short, start_, at);
        }
        auto const limit = value_limit();
        if (size > limit - start_) {
            return fail(errc::document_overrun, start_, at);
        }
        bool const scope = part_ == part::scope;
        if (scope && start_ + size != limit) {
            return fail(errc::invalid_code_with_scope_length, frames_.top().start, at);
        }
        if (frames_.size() >= options_.limits.max_depth) {
            return fail(errc::depth_limit_exceeded, start_, at);
        }
        bool const array = !scope && type_ == element_type::array;
        auto const kind = array ? event_kind::array_begin : event_kind::document_begin;
        auto type = array ? element_type::array : element_type::document;
        if (scope) {
            type = element_type::javascript_with_scope;
        }
        auto const element = scope ? start_ : element_;
        out = make(kind);
        out.type = type;
        out.element = element;
        out.offset = start_;
        out.length = size;
        frames_.push(
            {
                .start = start_,
                .end = start_ + size,
                .count = 0,
                .element = element,
                .kind = array ? frame_kind::array : frame_kind::document,
                .type = type,
            },
            options_.limits.max_depth);
        part_ = part::plain;
        phase_ = phase::element;
        return {.consumed = at, .status = step_status::event};
    }

    step_result read_string_length(byte_view in, std::size_t& at, bool final) {
        auto const* p = gather(in, at, 4);
        if (p == nullptr) {
            return starve(at, final);
        }
        auto const declared = load_i32(p);
        if (declared < 0) {
            return fail(errc::negative_length, string_, at);
        }
        if (declared == 0) {
            return fail(errc::invalid_string_length, string_, at);
        }
        auto const size = static_cast<std::size_t>(declared);
        std::size_t const tail = part_ == part::db_pointer_namespace ? 12 : 0;
        auto const limit = value_limit();
        if (size + tail > limit - string_ - 4) {
            return fail(errc::element_overrun, string_, at);
        }
        if (size - 1 > options_.limits.max_string_size) {
            return fail(errc::size_limit_exceeded, string_, at);
        }
        length_ = remaining_ = size - 1;
        start_text();
        phase_ = phase::string_payload;
        return {.consumed = at, .status = step_status::need_more};
    }

    step_result read_string_payload(byte_view in, std::size_t& at, bool final, event& out) {
        auto const avail = in.size() - at;
        auto const k = (std::min)(remaining_, avail);
        auto const* base = in.data() + at;
        if (auto bad = utf8_.feed({base, k}, pos_)) {
            return fail(errc::invalid_utf8, *bad, at);
        }
        bool const complete = remaining_ == k && avail > k;
        if (!complete && k == 0) {
            return starve(at, final);
        }
        if (complete) {
            if (byte_at(in, at + k) != 0) {
                return fail(errc::unterminated_string, pos_ + k, at);
            }
            if (!utf8_.complete()) {
                return fail(errc::invalid_utf8, utf8_.pending_offset(), at);
            }
            // The scope's length field must still fit inside the code with scope.
            if (part_ == part::code && value_limit() - (pos_ + k + 1) < 4) {
                return fail(errc::invalid_code_with_scope_length, frames_.top().start, at);
            }
        }
        auto const kind = part_ == part::db_pointer_namespace ? event_kind::db_pointer_namespace
                                                              : event_kind::text;
        out = make(kind);
        out.offset = string_;
        out.length = length_;
        out.delivered = delivered_;
        out.data = {base, k};
        out.partial = !complete;
        if (!complete) {
            delivered_ += k;
            remaining_ -= k;
            advance(at, k);
            return {.consumed = at, .status = step_status::event};
        }
        remaining_ = 0;
        advance(at, k + 1);
        switch (part_) {
            case part::db_pointer_namespace:
                need_ = 12;
                part_ = part::db_pointer_id;
                phase_ = phase::fixed;
                break;
            case part::code:
                start_ = pos_;
                part_ = part::scope;
                phase_ = phase::container_length;
                break;
            default: phase_ = phase::element; break;
        }
        return {.consumed = at, .status = step_status::event};
    }

    step_result read_binary_header(byte_view in, std::size_t& at, bool final) {
        auto const* p = gather(in, at, 5);
        if (p == nullptr) {
            return starve(at, final);
        }
        auto const declared = load_i32(p);
        subtype_ = static_cast<std::uint8_t>(p[4]);
        if (declared < 0) {
            return fail(errc::negative_length, value_, at);
        }
        auto const size = static_cast<std::size_t>(declared);
        if (size > value_limit() - value_ - 5) {
            return fail(errc::element_overrun, value_, at);
        }
        if (subtype_ == binary_subtype::binary_old) {
            if (size < 4) {
                return fail(errc::invalid_old_binary_length, value_ + 5, at);
            }
            outer_ = declared;
            phase_ = phase::binary_old;
            return {.consumed = at, .status = step_status::need_more};
        }
        if (size > options_.limits.max_binary_size) {
            return fail(errc::size_limit_exceeded, value_, at);
        }
        length_ = remaining_ = size;
        delivered_ = 0;
        phase_ = phase::binary_payload;
        return {.consumed = at, .status = step_status::need_more};
    }

    step_result read_binary_old(byte_view in, std::size_t& at, bool final) {
        auto const* p = gather(in, at, 4);
        if (p == nullptr) {
            return starve(at, final);
        }
        auto const inner = load_i32(p);
        if (inner != outer_ - 4) {
            return fail(errc::invalid_old_binary_length, value_ + 5, at);
        }
        auto const size = static_cast<std::size_t>(inner);
        if (size > options_.limits.max_binary_size) {
            return fail(errc::size_limit_exceeded, value_, at);
        }
        length_ = remaining_ = size;
        delivered_ = 0;
        phase_ = phase::binary_payload;
        return {.consumed = at, .status = step_status::need_more};
    }

    step_result read_binary_payload(byte_view in, std::size_t& at, bool final, event& out) {
        auto const k = (std::min)(remaining_, in.size() - at);
        bool const complete = k == remaining_;
        if (!complete && k == 0) {
            return starve(at, final);
        }
        out = make(event_kind::binary);
        out.subtype = subtype_;
        out.length = length_;
        out.delivered = delivered_;
        out.data = {in.data() + at, k};
        out.partial = !complete;
        delivered_ += k;
        remaining_ -= k;
        advance(at, k);
        if (complete) {
            phase_ = phase::element;
        }
        return {.consumed = at, .status = step_status::event};
    }

    step_result read_cstring(byte_view in, std::size_t& at, bool final, event& out) {
        auto const room = value_limit() - pos_;
        auto const window = (std::min)(room, in.size() - at);
        auto const* base = in.data() + at;
        auto const* zero =
            (window != 0u) ? static_cast<std::byte const*>(std::memchr(base, 0, window)) : nullptr;
        auto const k = (zero != nullptr) ? static_cast<std::size_t>(zero - base) : window;
        if ((zero == nullptr) && window == room) {
            return fail(errc::unterminated_cstring, start_, at);
        }
        if ((zero == nullptr) && window == 0) {
            return starve(at, final);
        }
        if (k > options_.limits.max_string_size - delivered_) {
            return fail(errc::size_limit_exceeded, start_, at);
        }
        if (auto bad = utf8_.feed({base, k}, pos_)) {
            return fail(errc::invalid_utf8, *bad, at);
        }
        if ((zero != nullptr) && !utf8_.complete()) {
            return fail(errc::invalid_utf8, utf8_.pending_offset(), at);
        }
        bool const options = part_ == part::regex_options;
        if (options && options_.regex_options == regex_option_policy::sorted) {
            for (std::size_t i = 0; i < k; ++i) {
                auto const b = static_cast<std::uint8_t>(base[i]);
                if (b <= previous_option_) {
                    return fail(errc::unsorted_regex_options, start_, at);
                }
                previous_option_ = b;
            }
        }
        out = make(options ? event_kind::regex_options : event_kind::regex_pattern);
        out.data = {base, k};
        out.delivered = delivered_;
        out.partial = (zero == nullptr);
        if (zero == nullptr) {
            delivered_ += k;
            advance(at, k);
            return {.consumed = at, .status = step_status::event};
        }
        out.length = delivered_ + k;
        advance(at, k + 1);
        if (options) {
            part_ = part::plain;
            phase_ = phase::element;
        } else {
            part_ = part::regex_options;
            start_ = pos_;
            start_text();
        }
        return {.consumed = at, .status = step_status::event};
    }

    step_result read_code_with_scope(byte_view in, std::size_t& at, bool final, event& out) {
        auto const* p = gather(in, at, 4);
        if (p == nullptr) {
            return starve(at, final);
        }
        auto const declared = load_i32(p);
        if (declared < 0) {
            return fail(errc::negative_length, value_, at);
        }
        if (declared < 14) {
            return fail(errc::invalid_code_with_scope_length, value_, at);
        }
        auto const size = static_cast<std::size_t>(declared);
        if (size > value_limit() - value_) {
            return fail(errc::element_overrun, value_, at);
        }
        if (frames_.size() >= options_.limits.max_depth) {
            return fail(errc::depth_limit_exceeded, value_, at);
        }
        out = make(event_kind::code_with_scope_begin);
        out.length = size;
        frames_.push(
            {
                .start = value_,
                .end = value_ + size,
                .count = 0,
                .element = element_,
                .kind = frame_kind::code_with_scope,
                .type = element_type::javascript_with_scope,
            },
            options_.limits.max_depth);
        string_ = pos_;
        part_ = part::code;
        phase_ = phase::string_length;
        return {.consumed = at, .status = step_status::event};
    }

    step_result close_code_with_scope(std::size_t at, event& out) noexcept {
        auto const closed = frames_.pop();
        out = event{};
        out.kind = event_kind::code_with_scope_end;
        out.type = element_type::javascript_with_scope;
        out.element = closed.element;
        out.offset = closed.start;
        out.length = closed.end - closed.start;
        out.depth = static_cast<std::uint32_t>(frames_.size());
        type_ = element_type::javascript_with_scope;
        phase_ = phase::element;
        return {.consumed = at, .status = step_status::event};
    }

public:
    /** Bind options and a resource for nesting beyond 16 levels.
        @param options Limits and policies.
        @param resource Non-null resource that outlives the machine.
    */
    machine(parse_options const& options, std::pmr::memory_resource* resource)
        : options_(options), frames_(resource) {}

    /** Start over at absolute offset zero, forgetting any failure. */
    void reset() noexcept {
        restart();
        pos_ = 0;
        input_end_.reset();
    }

    /** Prepare the next root of a sequence at the current absolute offset. */
    void restart() noexcept {
        frames_.clear();
        phase_ = phase::root;
        part_ = part::plain;
        have_ = 0;
        total_elements_ = 0;
        error_ = errc::success;
        error_offset_ = 0;
    }

    /** Examine input from the saved state and return after at most one event.
        @param in Input following every byte consumed so far.
        @param final True when no byte follows `in`.
        @param out Receives the event when the status is event.
        @return Bytes consumed and what the step produced.
    */
    step_result step(byte_view in, bool final, event& out) {
        if (phase_ == phase::failed) {
            return {.consumed = 0, .status = step_status::failed};
        }
        if (phase_ == phase::done) {
            return {.consumed = 0, .status = step_status::done};
        }
        if (final) {
            input_end_ = pos_ + in.size();
            if (!frames_.empty() && frames_[0].end > *input_end_) {
                return fail(errc::document_overrun, frames_[0].start, 0);
            }
        }
        std::size_t at = 0;
        for (;;) {
            step_result r{};
            switch (phase_) {
                case phase::root: return read_root(in, at, final, out);
                case phase::element: r = read_element(in, at, final, out); break;
                case phase::key: return read_key(in, at, final, out);
                case phase::array_key: r = read_array_key(in, at, final); break;
                case phase::value: r = read_value(at, out); break;
                case phase::fixed: return read_fixed(in, at, final, out);
                case phase::container_length: return read_container(in, at, final, out);
                case phase::string_length: r = read_string_length(in, at, final); break;
                case phase::string_payload: return read_string_payload(in, at, final, out);
                case phase::binary_header: r = read_binary_header(in, at, final); break;
                case phase::binary_old: r = read_binary_old(in, at, final); break;
                case phase::binary_payload: return read_binary_payload(in, at, final, out);
                case phase::cstring: return read_cstring(in, at, final, out);
                case phase::code_with_scope_length: return read_code_with_scope(in, at, final, out);
                case phase::code_with_scope_end: return close_code_with_scope(at, out);
                case phase::done: return {.consumed = at, .status = step_status::done};
                case phase::failed: return {.consumed = at, .status = step_status::failed};
            }
            // A transition without an event continues while input remains;
            // a need_more from a phase that ran out of input returns.
            if (r.status != step_status::need_more || phase_ == phase::failed) {
                return r;
            }
            if (at == in.size() && phase_ != phase::value) {
                return {.consumed = at, .status = step_status::need_more};
            }
        }
    }

    /** Whether the root document is complete. */
    [[nodiscard]] bool done() const noexcept { return phase_ == phase::done; }

    /** Whether the machine has failed. */
    [[nodiscard]] bool failed() const noexcept { return phase_ == phase::failed; }

    /** Whether the machine waits for the first byte of a root. */
    [[nodiscard]] bool at_root() const noexcept { return phase_ == phase::root && have_ == 0; }

    /** The failure, or success. */
    [[nodiscard]] errc error() const noexcept { return error_; }

    /** The absolute offset documented for the failure. */
    [[nodiscard]] std::size_t error_offset() const noexcept { return error_offset_; }

    /** Absolute offset of the next byte to examine. */
    [[nodiscard]] std::size_t position() const noexcept { return pos_; }

    /** The options in effect. */
    [[nodiscard]] parse_options const& options() const noexcept { return options_; }
};

}  // namespace webcpp::data_formats::bson::detail

#endif  // WEBCPP_DATA_FORMATS_BSON_DETAIL_MACHINE_HPP
