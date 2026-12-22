// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_SINK_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_SINK_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/diagnostic.hpp>

#include <concepts>
#include <cstring>
#include <limits>

namespace webcpp::data_formats::bencode {

/** A synchronous destination that accepts an entire span or returns an error.

 The span is borrowed only during write. A failure commits none of that span.
 A sink accepting partial writes needs an adapter with its own buffering.
 @tparam Sink Destination with a synchronous write operation.
*/
template <class Sink>
concept byte_sink_for = requires(Sink& sink, byte_view input) {
    { sink.write(input) } -> std::same_as<result<void>>;
};

/** Writes to the unfilled suffix of caller-owned storage. */
class span_sink {
    buffer target_;
    std::size_t written_{};

public:
    /** Binds storage that outlives every call to write.
     @param target Writable storage to fill from the beginning.
    */
    explicit span_sink(buffer target) noexcept : target_(target) {}

    /** Copies a complete segment in linear time, with no allocation.
     @param input Segment to append to the accepted prefix.
     @pre The input does not overlap the output.
     @return Success or insufficient_buffer, leaving the target intact on failure.
    */
    [[nodiscard]] result<void> write(byte_view input) noexcept {
        if (input.size() > target_.size() - written_) {
            return fail(errc::insufficient_buffer, written_, stage::serialize);
        }
        if (!input.empty()) {
            std::memcpy(target_.data() + written_, input.data(), input.size());
            written_ += input.size();
        }
        return {};
    }

    /** Returns the accepted byte count in constant time.
     @return Number of bytes copied into the target.
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return written_; }
};

/** Counts accepted bytes without reading the payload or allocating storage. */
class count_sink {
    std::size_t written_{};

public:
    /** Checks the sum before updating the count in constant time.
     @param input Segment whose length contributes to the total.
     @return Success, or output_limit_exceeded if the sum would overflow.
    */
    [[nodiscard]] result<void> write(byte_view input) noexcept {
        // The parentheses keep windows.h's max macro out.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (input.size() > (std::numeric_limits<std::size_t>::max)() - written_) {
            return fail(errc::output_limit_exceeded, written_, stage::serialize);
        }
        written_ += input.size();
        return {};
    }

    /** Returns the accepted byte count in constant time.
     @return Sum of all accepted segment lengths.
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return written_; }
};

}  // namespace webcpp::data_formats::bencode

#endif  // WEBCPP_DATA_FORMATS_BENCODE_SINK_HPP
