// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_SERIALIZER_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_SERIALIZER_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/adapters/emit.hpp>
#include <webcpp/data_formats/bencode/encoder.hpp>

#include <boost/compat/move_only_function.hpp>

#include <concepts>
#include <cstddef>
#include <exception>
#include <span>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::bencode {

namespace detail {
/** A cursor emits a single encoder operation on each successful call. */
template <class Cursor>
concept output_cursor =
    std::move_constructible<Cursor> && requires(Cursor& cursor, encoder<pull_sink>& writer) {
        { cursor(writer) } -> std::same_as<result<void>>;
    };
}  // namespace detail

/** A stable source with a described adapter or an ADL bencode_cursor overload.

 The cursor must describe exactly one root. On success each call submits one
 encoder operation. Any borrowed bytes, including signed decimal spellings,
 must survive until the next call, completion or reset. Machine integers are
 formatted into serializer storage. A cursor can own move-only traversal state.
 @tparam T Application source type.
*/
template <class T>
concept serializable = requires(T const& source) {
    { bencode_cursor(source) } -> detail::output_cursor;
};

/** Incrementally writes canonical Bencode from a borrowed application source.

 A read can stop inside a length, payload, decimal or delimiter sequence.
 Only the pending operation, traversal state and previous keys are retained.
 The cursor can allocate at binding and object keys can allocate during reads.
 Operations on a single serializer are synchronous and non-reentrant.
*/
class serializer {
    using writer = encoder<detail::pull_sink>;
    using code = boost::system::error_code;

    detail::pull_sink sink_{};
    writer writer_{sink_};
    boost::compat::move_only_function<result<void>(writer&) &> next_;
    code failure_;
    bool done_{};

    void advance() {
        sink_.emitted = false;
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        try {
#endif
            auto const r = next_(writer_);
            if (auto const& failure = writer_.packet_.failure()) {
                failure_ = failure->code;
            } else if (!r && r.error().code != errc::success) {
                failure_ = r.error().code;
            } else if (!r || !sink_.emitted) {
                failure_ = errc::invalid_state;
            }
#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
        } catch (...) {
            failure_ = errc::invalid_state;
            next_ = nullptr;
            std::rethrow_exception(std::current_exception());
        }
#endif
    }

public:
    /** Constructs an unbound serializer. */
    serializer() = default;
    /** A traversal cannot be copied. */
    serializer(serializer const&) = delete;
    /** A traversal cannot be assigned. */
    serializer& operator=(serializer const&) = delete;

    /** Borrows a stable source and abandons any previous traversal.

     No bytes are emitted. A null pointer unbinds the serializer. Failure to
     construct the new cursor leaves the previous traversal intact.
     @tparam T Source with an associated Bencode cursor.
     @param source Source to traverse, or a null pointer.
     @param options Limits for the new root.
     @pre Keep the source and its referenced data alive and unchanged until
     completion, failure or another reset.
    */
    template <serializable T>
    void reset(T const* source, serialize_options options = {}) {
        decltype(next_) cursor;
        if (source) {
            cursor = bencode_cursor(*source);
        }
        next_ = std::move(cursor);
        writer_.restart(options);
        failure_.clear();
        done_ = false;
    }

    /** Tests whether the current root has been fully delivered.
     @return True only after the final byte, until the next reset.
    */
    [[nodiscard]] bool done() const noexcept { return done_; }

    /** Writes up to the requested capacity and borrows the filled prefix.

     Zero capacity while pending reports insufficient_buffer without advancing.
     After completion, reads succeed with an empty result. A cursor or encoding
     failure persists until reset and invalidates all output, even bytes from
     earlier reads. Cursor exceptions propagate and require a reset.
     @param data Writable storage disjoint from the source and cursor.
     @param n Capacity in bytes.
     @param ec Receives the error, or is cleared on success.
     @return A view valid until the caller reuses or destroys the buffer,
     or an empty view on error.
    */
    [[nodiscard]] std::string_view read(char* data, std::size_t n, code& ec) {
        ec = failure_;
        if (ec || done_) {
            return {};
        }
        if (!next_) {
            ec = errc::invalid_state;
            return {};
        }
        if (n == 0 || data == nullptr) {
            ec = n != 0 ? errc::invalid_argument : errc::insufficient_buffer;
            return {};
        }
        auto const output = std::as_writable_bytes(std::span(data, n));
        auto& packet = writer_.packet_;
        std::size_t count{};
        while (count < n && !done_) {
            if (packet.empty()) {
                advance();
                if (failure_) {
                    ec = failure_;
                    next_ = nullptr;
                    return {};
                }
            }
            count += packet.copy_into(output.subspan(count));
            if (writer_.done()) {
                done_ = true;
                next_ = nullptr;
            }
        }
        return {data, count};
    }

    /** Writes into an array using its complete extent.
     @tparam N Capacity in bytes.
     @param buf Writable array disjoint from the source and cursor.
     @param ec Receives the error, or is cleared on success.
     @return The filled prefix of the array, or an empty view on error.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): a caller's array keeps its capacity in its type
    [[nodiscard]] std::string_view read(char (&buf)[N], code& ec) {
        return read(buf, N, ec);
    }

#ifndef WEBCPP_DATA_FORMATS_BENCODE_NO_EXCEPTIONS
    /** Writes a chunk.

     Throws `boost::system::system_error` on a serialization or buffer error.
     @param data Writable storage disjoint from the source and cursor.
     @param n Capacity in bytes.
     @return The filled prefix, empty on completion.
    */
    [[nodiscard]] std::string_view read(char* data, std::size_t n) {
        code ec;
        auto const chunk = read(data, n, ec);
        if (ec) {
            boost::system::throw_exception_from_error(ec, BOOST_CURRENT_LOCATION);
        }
        return chunk;
    }

    /** Writes into an array.

     Throws `boost::system::system_error` on a serialization or buffer error.
     @tparam N Capacity in bytes.
     @param buf Writable array disjoint from the source and cursor.
     @return The filled prefix, empty on completion.
    */
    template <std::size_t N>
    // NOLINTNEXTLINE(modernize-avoid-c-arrays): a caller's array keeps its capacity in its type
    [[nodiscard]] std::string_view read(char (&buf)[N]) {
        return read(buf, N);
    }
#endif
};

}  // namespace webcpp::data_formats::bencode

#endif  // WEBCPP_DATA_FORMATS_BENCODE_SERIALIZER_HPP
