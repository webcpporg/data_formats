// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_ENCODER_HPP
#define WEBCPP_DATA_FORMATS_BSON_ENCODER_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/detail/stack.hpp>
#include <webcpp/data_formats/bson/detail/utf8.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/sink.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/charconv/to_chars.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string_view>

namespace webcpp::data_formats::bson {

namespace detail {

/** Whether regex options are in strictly ascending byte order. */
[[nodiscard]] constexpr bool sorted_options(std::string_view options) noexcept {
    for (std::size_t i = 1; i < options.size(); ++i) {
        if (static_cast<unsigned char>(options[i - 1]) >= static_cast<unsigned char>(options[i])) {
            return false;
        }
    }
    return true;
}

}  // namespace detail

/** A validating push encoder writing one BSON document to a seekable sink.

    Every operation checks its place in the document and its argument, then
    writes complete bytes. Lengths are written as placeholders and patched
    when the document, array or code with scope closes; a key's type byte is
    patched when its value arrives, so keys are never copied. The sink must
    therefore satisfy encoder_sink: a forward-only sink is refused at
    compile time.

    The protocol: the first operation is begin_document() (the root); inside
    a document each value follows key(); inside an array values follow each
    other and their keys "0", "1", ... are generated; begin_code_with_scope()
    is followed by exactly one begin_document() ... end_document() (the
    scope) and end_code_with_scope(). A misplaced or invalid call is refused
    without repairing anything, and the first failure is returned by every
    later call until reset(). done() is true once the root has closed.

    The output is canonical: lengths are exact, booleans are 0x00 or 0x01,
    binary subtype 0x02 gets its inner length, regex options must already be
    strictly ascending (unsorted_regex_options otherwise), keys and regex
    strings must not contain 0x00 (embedded_null) and every text must be
    UTF-8 (invalid_utf8). double and decimal128 bits are written verbatim.
    @tparam Sink A seekable sink such as span_sink or append_sink.
*/
template <class Sink>
    requires encoder_sink<Sink>
class encoder {
    using code = boost::system::error_code;
    using status = boost::system::result<void>;

    enum class frame_kind : std::uint8_t { document, array, code_with_scope };

    struct frame {
        std::size_t start;
        std::size_t count;
        std::size_t key_at;
        frame_kind kind;
        bool key_pending;
        std::uint8_t stage;
    };

    Sink& sink_;
    encode_options options_;
    detail::small_stack<frame, 16> frames_;
    code failure_;
    std::size_t root_start_{};
    std::size_t total_{};
    std::size_t terminators_{};
    bool done_{};

    status reject(errc why) {
        failure_ = make_error_code(why);
        return failure_;
    }

    bool put(byte_view bytes) {
        code ec;
        sink_.write(bytes, ec);
        if (ec) {
            failure_ = ec;
        }
        return !ec;
    }

    bool put_byte(std::uint8_t b) {
        auto const v = static_cast<std::byte>(b);
        return put({&v, 1});
    }

    template <class T>
    bool put_le(T v) {
        std::array<std::byte, sizeof(T)> bytes{};
        detail::store_le(bytes.data(), v);
        return put(bytes);
    }

    bool patch(std::size_t at, byte_view bytes) {
        code ec;
        sink_.patch(at, bytes, ec);
        if (ec) {
            failure_ = ec;
        }
        return !ec;
    }

    /** Whether n more bytes keep the root, with its pending terminators, in bounds. */
    [[nodiscard]] bool fits(std::size_t n) const noexcept {
        auto const limit = (std::min)(options_.limits.max_document_size, format_max_size);
        auto const used = sink_.position() - root_start_;
        return used <= limit && n <= limit - used && terminators_ <= limit - used - n;
    }

    status elements_left(frame const& f) {
        if (f.count >= options_.limits.max_elements ||
            total_ >= options_.limits.max_total_elements) {
            return reject(errc::element_limit_exceeded);
        }
        return {};
    }

    /** Write the header of the next element of an array: its type and decimal index key. */
    status begin_array_element(frame& f, element_type t, std::size_t n) {
        if (auto ok = elements_left(f); !ok) {
            return ok;
        }
        std::array<char, 24> digits{};
        auto const r =
            boost::charconv::to_chars(digits.data(), digits.data() + digits.size(), f.count);
        auto const width = static_cast<std::size_t>(r.ptr - digits.data());
        if (!fits(width + 2 + n)) {
            return reject(errc::document_too_large);
        }
        if (!put_byte(static_cast<std::uint8_t>(t)) ||
            !put(as_bytes(std::string_view(digits.data(), width))) || !put_byte(0)) {
            return failure_;
        }
        ++f.count;
        ++total_;
        return {};
    }

    /** Write the element header of a value of type t and payload size n. */
    status begin_value(element_type t, std::size_t n) {
        if (frames_.empty()) {
            if (done_) {
                return reject(errc::invalid_state);
            }
            if (t != element_type::document) {
                return reject(errc::root_not_document);
            }
            root_start_ = sink_.position();
            if (!fits(n)) {
                return reject(errc::document_too_large);
            }
            return {};
        }
        auto& f = frames_.top();
        switch (f.kind) {
            case frame_kind::document: {
                if (!f.key_pending) {
                    return reject(errc::missing_key);
                }
                if (!fits(n)) {
                    return reject(errc::document_too_large);
                }
                auto const b = static_cast<std::byte>(t);
                if (!patch(f.key_at, {&b, 1})) {
                    return failure_;
                }
                f.key_pending = false;
                return {};
            }
            case frame_kind::array: return begin_array_element(f, t, n);
            case frame_kind::code_with_scope:
                if (f.stage != 0 || t != element_type::document) {
                    return reject(errc::invalid_state);
                }
                if (!fits(n)) {
                    return reject(errc::document_too_large);
                }
                f.stage = 1;
                return {};
        }
        return {};
    }

    status open(frame_kind kind) {
        if (failure_) {
            return failure_;
        }
        if (frames_.size() >= options_.limits.max_depth) {
            return reject(errc::depth_limit_exceeded);
        }
        auto const type = kind == frame_kind::array ? element_type::array : element_type::document;
        if (auto ok = begin_value(type, 5); !ok) {
            return ok;
        }
        auto const start = sink_.position();
        if (!put_le<std::uint32_t>(0)) {
            return failure_;
        }
        frames_.push({start, 0, 0, kind, false, 0}, options_.limits.max_depth);
        ++terminators_;
        return {};
    }

    status close(frame_kind kind) {
        if (failure_) {
            return failure_;
        }
        if (frames_.empty() || frames_.top().kind != kind || frames_.top().key_pending) {
            return reject(errc::invalid_state);
        }
        if (!put_byte(0)) {
            return failure_;
        }
        --terminators_;
        auto const f = frames_.pop();
        std::array<std::byte, 4> length{};
        detail::store_le(length.data(), static_cast<std::uint32_t>(sink_.position() - f.start));
        if (!patch(f.start, length)) {
            return failure_;
        }
        if (frames_.empty()) {
            done_ = true;
        } else if (frames_.top().kind == frame_kind::code_with_scope) {
            frames_.top().stage = 2;
        }
        return {};
    }

    status check_text(std::string_view s) {
        if (detail::find_invalid_utf8(s)) {
            return reject(errc::invalid_utf8);
        }
        if (s.size() > options_.limits.max_string_size || s.size() >= format_max_size) {
            return reject(errc::size_limit_exceeded);
        }
        return {};
    }

    bool put_string(std::string_view s) {
        return put_le(static_cast<std::uint32_t>(s.size() + 1)) && put(as_bytes(s)) && put_byte(0);
    }

    status string_like(element_type t, std::string_view s) {
        if (failure_) {
            return failure_;
        }
        if (auto ok = check_text(s); !ok) {
            return ok;
        }
        if (auto ok = begin_value(t, 4 + s.size() + 1); !ok) {
            return ok;
        }
        if (!put_string(s)) {
            return failure_;
        }
        return {};
    }

    template <std::size_t N>
    status fixed(element_type t, std::array<std::byte, N> const& bytes) {
        if (failure_) {
            return failure_;
        }
        if (auto ok = begin_value(t, N); !ok) {
            return ok;
        }
        if (!put(bytes)) {
            return failure_;
        }
        return {};
    }

    status u64(element_type t, std::uint64_t v) {
        std::array<std::byte, 8> bytes{};
        detail::store_le(bytes.data(), v);
        return fixed(t, bytes);
    }

    status empty(element_type t) { return fixed(t, std::array<std::byte, 0>{}); }

public:
    /** Bind a sink and options; nesting beyond 16 levels uses a resource.
        @param sink Destination kept alive while the encoder is used.
        @param options Output limits.
        @param resource Non-null resource that outlives the encoder.
    */
    explicit encoder(Sink& sink, encode_options const& options = encode_options(),
                     std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : sink_(sink), options_(options), frames_(resource) {}

    /** An encoder writes one sink and is not copyable. */
    encoder(encoder const&) = delete;
    /** An encoder writes one sink and is not assignable. */
    encoder& operator=(encoder const&) = delete;

    /** Forget the document in progress and the failure; keep the sink and options.

        The next root starts at the sink's current position.
    */
    void reset() noexcept {
        frames_.clear();
        failure_.clear();
        root_start_ = total_ = terminators_ = 0;
        done_ = false;
    }

    /** Whether the root document is complete and no failure occurred.
        @return True after the root's end_document().
    */
    [[nodiscard]] bool done() const noexcept { return done_ && !failure_; }

    /** The sticky failure.
        @return The first error, or a clear code.
    */
    [[nodiscard]] code error() const noexcept { return failure_; }

    /** Whether the next operation must be key(): the innermost open value is
        a document whose last key, if any, already has its value.
        @return True inside a document waiting for a key.
    */
    [[nodiscard]] bool expects_key() const noexcept {
        return !frames_.empty() && frames_.top().kind == frame_kind::document &&
               !frames_.top().key_pending;
    }

    /** Report the first failure or an unfinished root.
        @return Success when exactly one complete root was written, otherwise
        the failure or incomplete_document.
    */
    [[nodiscard]] status finish() const {
        if (failure_) {
            return failure_;
        }
        if (!done_) {
            return make_error_code(errc::incomplete_document);
        }
        return {};
    }

    /** Write a key; the next operation writes its value.
        @param name Element name: UTF-8 without 0x00.
        @return Success or the failure.
    */
    [[nodiscard]] status key(std::string_view name) {
        if (failure_) {
            return failure_;
        }
        if (frames_.empty() || frames_.top().kind != frame_kind::document ||
            frames_.top().key_pending) {
            return reject(errc::unexpected_key);
        }
        if (name.contains('\0')) {
            return reject(errc::embedded_null);
        }
        if (detail::find_invalid_utf8(name)) {
            return reject(errc::invalid_utf8);
        }
        if (name.size() > options_.limits.max_key_size) {
            return reject(errc::size_limit_exceeded);
        }
        auto& f = frames_.top();
        if (auto ok = elements_left(f); !ok) {
            return ok;
        }
        if (!fits(name.size() + 2)) {
            return reject(errc::document_too_large);
        }
        auto const at = sink_.position();
        if (!put_byte(0) || !put(as_bytes(name)) || !put_byte(0)) {
            return failure_;
        }
        f.key_at = at;
        f.key_pending = true;
        ++f.count;
        ++total_;
        return {};
    }

    /** Open a document: the root, a value, or the scope of a code with scope.
        @return Success or the failure.
    */
    [[nodiscard]] status begin_document() { return open(frame_kind::document); }

    /** Close the innermost document.
        @return Success or the failure.
    */
    [[nodiscard]] status end_document() { return close(frame_kind::document); }

    /** Open an array.
        @return Success or the failure.
    */
    [[nodiscard]] status begin_array() { return open(frame_kind::array); }

    /** Close the innermost array.
        @return Success or the failure.
    */
    [[nodiscard]] status end_array() { return close(frame_kind::array); }

    /** Write a double, bits preserved.
        @param v Value.
        @return Success or the failure.
    */
    [[nodiscard]] status float64(double v) {
        return u64(element_type::float64, std::bit_cast<std::uint64_t>(v));
    }

    /** Write a UTF-8 string; embedded zeroes are allowed.
        @param s Content.
        @return Success or the failure.
    */
    [[nodiscard]] status string(std::string_view s) { return string_like(element_type::string, s); }

    /** Write binary data.
        @param data Bytes; for subtype 0x02 the inner payload, to which the
        inner length is added.
        @param subtype Any subtype byte, binary_subtype::generic by default.
        @return Success or the failure.
    */
    [[nodiscard]] status binary(byte_view data, std::uint8_t subtype = binary_subtype::generic) {
        if (failure_) {
            return failure_;
        }
        bool const old = subtype == binary_subtype::binary_old;
        if (data.size() > options_.limits.max_binary_size ||
            data.size() > format_max_size - (old ? 4 : 0)) {
            return reject(errc::size_limit_exceeded);
        }
        auto const n = data.size() + (old ? 4 : 0);
        if (auto ok = begin_value(element_type::binary, 5 + n); !ok) {
            return ok;
        }
        if (!put_le(static_cast<std::uint32_t>(n)) || !put_byte(subtype)) {
            return failure_;
        }
        if (old && !put_le(static_cast<std::uint32_t>(data.size()))) {
            return failure_;
        }
        if (!put(data)) {
            return failure_;
        }
        return {};
    }

    /** Write undefined (deprecated by the specification).
        @return Success or the failure.
    */
    [[nodiscard]] status undefined() { return empty(element_type::undefined); }

    /** Write an ObjectId.
        @param id The 12 bytes.
        @return Success or the failure.
    */
    [[nodiscard]] status object_id(bson::object_id const& id) {
        return fixed(element_type::object_id, id.bytes);
    }

    /** Write a boolean.
        @param b Value.
        @return Success or the failure.
    */
    [[nodiscard]] status boolean(bool b) {
        return fixed(element_type::boolean,
                     std::array<std::byte, 1>{static_cast<std::byte>(b ? 1 : 0)});
    }

    /** Write a UTC datetime.
        @param milliseconds Since the Unix epoch.
        @return Success or the failure.
    */
    [[nodiscard]] status datetime(std::int64_t milliseconds) {
        return u64(element_type::datetime, static_cast<std::uint64_t>(milliseconds));
    }

    /** Write null.
        @return Success or the failure.
    */
    [[nodiscard]] status null() { return empty(element_type::null); }

    /** Write a regular expression.
        @param pattern UTF-8 without 0x00.
        @param options UTF-8 without 0x00, in strictly ascending byte order.
        @return Success or the failure.
    */
    [[nodiscard]] status regex(std::string_view pattern, std::string_view options) {
        if (failure_) {
            return failure_;
        }
        if (pattern.contains('\0') || options.contains('\0')) {
            return reject(errc::embedded_null);
        }
        if (auto ok = check_text(pattern); !ok) {
            return ok;
        }
        if (auto ok = check_text(options); !ok) {
            return ok;
        }
        if (!detail::sorted_options(options)) {
            return reject(errc::unsorted_regex_options);
        }
        if (auto ok = begin_value(element_type::regex, pattern.size() + options.size() + 2); !ok) {
            return ok;
        }
        if (!put(as_bytes(pattern)) || !put_byte(0) || !put(as_bytes(options)) || !put_byte(0)) {
            return failure_;
        }
        return {};
    }

    /** Write a DBPointer (deprecated by the specification).
        @param collection Namespace string, UTF-8.
        @param id ObjectId.
        @return Success or the failure.
    */
    [[nodiscard]] status db_pointer(std::string_view collection, bson::object_id const& id) {
        if (failure_) {
            return failure_;
        }
        if (auto ok = check_text(collection); !ok) {
            return ok;
        }
        if (auto ok = begin_value(element_type::db_pointer, 4 + collection.size() + 1 + 12); !ok) {
            return ok;
        }
        if (!put_string(collection) || !put(id.bytes)) {
            return failure_;
        }
        return {};
    }

    /** Write JavaScript code.
        @param code UTF-8.
        @return Success or the failure.
    */
    [[nodiscard]] status javascript(std::string_view code) {
        return string_like(element_type::javascript, code);
    }

    /** Write a symbol (deprecated by the specification).
        @param s UTF-8.
        @return Success or the failure.
    */
    [[nodiscard]] status symbol(std::string_view s) { return string_like(element_type::symbol, s); }

    /** Open a code with scope; the scope document follows.
        @param code UTF-8.
        @return Success or the failure.
    */
    [[nodiscard]] status begin_code_with_scope(std::string_view code) {
        if (failure_) {
            return failure_;
        }
        if (frames_.size() >= options_.limits.max_depth) {
            return reject(errc::depth_limit_exceeded);
        }
        if (auto ok = check_text(code); !ok) {
            return ok;
        }
        if (auto ok = begin_value(element_type::javascript_with_scope, 4 + 4 + code.size() + 1 + 5);
            !ok) {
            return ok;
        }
        auto const start = sink_.position();
        if (!put_le<std::uint32_t>(0) || !put_string(code)) {
            return failure_;
        }
        frames_.push({start, 0, 0, frame_kind::code_with_scope, false, 0},
                     options_.limits.max_depth);
        return {};
    }

    /** Close a code with scope after its scope document.
        @return Success or the failure.
    */
    [[nodiscard]] status end_code_with_scope() {
        if (failure_) {
            return failure_;
        }
        if (frames_.empty() || frames_.top().kind != frame_kind::code_with_scope ||
            frames_.top().stage != 2) {
            return reject(errc::invalid_state);
        }
        auto const f = frames_.pop();
        std::array<std::byte, 4> length{};
        detail::store_le(length.data(), static_cast<std::uint32_t>(sink_.position() - f.start));
        if (!patch(f.start, length)) {
            return failure_;
        }
        return {};
    }

    /** Write an int32.
        @param v Value.
        @return Success or the failure.
    */
    [[nodiscard]] status int32(std::int32_t v) {
        std::array<std::byte, 4> bytes{};
        detail::store_le(bytes.data(), static_cast<std::uint32_t>(v));
        return fixed(element_type::int32, bytes);
    }

    /** Write a timestamp.
        @param ts Increment and seconds.
        @return Success or the failure.
    */
    [[nodiscard]] status timestamp(bson::timestamp ts) {
        return u64(element_type::timestamp,
                   (static_cast<std::uint64_t>(ts.seconds) << 32U) | ts.increment);
    }

    /** Write an int64.
        @param v Value.
        @return Success or the failure.
    */
    [[nodiscard]] status int64(std::int64_t v) {
        return u64(element_type::int64, static_cast<std::uint64_t>(v));
    }

    /** Write a decimal128, bytes verbatim.
        @param d Value.
        @return Success or the failure.
    */
    [[nodiscard]] status decimal128(bson::decimal128 const& d) {
        return fixed(element_type::decimal128, d.bytes);
    }

    /** Write min key.
        @return Success or the failure.
    */
    [[nodiscard]] status min_key() { return empty(element_type::min_key); }

    /** Write max key.
        @return Success or the failure.
    */
    [[nodiscard]] status max_key() { return empty(element_type::max_key); }
};

}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_ENCODER_HPP
