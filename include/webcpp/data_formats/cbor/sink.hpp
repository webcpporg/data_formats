// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_SINK_HPP
#define WEBCPP_DATA_FORMATS_CBOR_SINK_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/diagnostic.hpp>

#include <cstring>
#include <limits>

namespace webcpp::data_formats::cbor {

/** A nonallocating all-or-error sink over caller-owned bytes.
 @tparam Traits The diagnostic capacity policy.
*/
template <class Traits = default_traits>
class basic_span_sink {
    /** Caller-owned writable output. */
    writable_bytes output_;
    /** Bytes accepted by this sink. */
    std::size_t position_{};

public:
    /** Binds caller-owned output at its beginning.
     @param output Writable storage that outlives the sink.
    */
    explicit basic_span_sink(writable_bytes output) : output_(output) {}

    /** Copies an entire span or leaves output unchanged on capacity failure.
     @param input Bytes valid for the duration of this synchronous call.
     @pre Input and output storage do not overlap.
     @return Success or output_too_small without a partial write.
    */
    [[nodiscard]] basic_result<void, Traits> write(bytes_view input) {
        if (input.size() > output_.size() - position_) {
            return detail::failure<Traits>(errc::output_too_small, error_stage::output);
        }
        if (!input.empty()) {
            std::memcpy(output_.data() + position_, input.data(), input.size());
        }
        position_ += input.size();
        return {};
    }

    /** Reports bytes accepted by this sink.
     @return The constant-time written byte count.
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return position_; }
};

/** A checked counting sink that neither reads payloads nor allocates.
 @tparam Traits The diagnostic capacity policy.
*/
template <class Traits = default_traits>
class basic_counting_sink {
    /** Bytes accepted by this counting operation. */
    std::size_t position_{};

public:
    /** Constructs a zero-count sink. */
    basic_counting_sink() = default;

    /** Counts an entire span or rejects arithmetic overflow.
     @param input A valid byte span whose payload is not inspected.
     @return Success or size_limit with an unchanged count.
    */
    [[nodiscard]] basic_result<void, Traits> write(bytes_view input) {
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (input.size() > (std::numeric_limits<std::size_t>::max)() - position_) {
            return detail::failure<Traits>(errc::size_limit, error_stage::resource);
        }
        position_ += input.size();
        return {};
    }

    /** Reports accepted encoded bytes.
     @return The constant-time count.
    */
    [[nodiscard]] std::size_t bytes_written() const noexcept { return position_; }
};

/** Default-capacity caller-buffer sink. */
using span_sink = basic_span_sink<>;
/** Default-capacity checked counting sink. */
using counting_sink = basic_counting_sink<>;

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_SINK_HPP
