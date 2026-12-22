// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_VALIDATE_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_VALIDATE_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <array>
#include <optional>
#include <webcpp/data_formats/bencode/basic_parser.hpp>

namespace webcpp::data_formats::bencode {

namespace detail {

/** Drive an index builder over one immutable document.
    @tparam H The internal index consumer.
    @param handler Consumer of structural events and scalar boundaries.
    @param input Stable source that will back the index.
    @param opts Document policy and limits.
    @param work Optional frame storage.
    @return Consumed input and completion status, or a located diagnostic.
*/
template <class H>
[[nodiscard]] result<progress> read_index(H& handler, byte_view input, parse_options opts,
                                          std::optional<parser_workspace> work) {
    auto const run = [&](parser_workspace storage) {
        reader<H, true> parser(handler, opts, storage, input);
        return parser.consume(input, true);
    };
    if (work) {
        return run(*work);
    }
    // The reader writes each frame before it reads it; zeroing 64 frames, 3 KiB on a 64-bit
    // target, would cost every document.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
    std::array<parser_frame, 64> frames;
    return run({frames});
}

}  // namespace detail

/** Read a stable buffer with caller-provided frames, borrowing keys in place.

    Returning flow::stop is terminal. Use basic_parser for incremental input.
    The stable reader checks dictionary keys in strictly increasing byte order.
    @tparam H Synchronous callback receiver.
    @param handler The receiver, borrowed for the duration of the call.
    @param input Immutable input bytes.
    @param opts Framing, policy and logical limits.
    @param work Frame storage disjoint from the source.
    @return Per-call progress or a located diagnostic, including any EOF failure.
*/
template <event_handler_for H>
[[nodiscard]] result<progress> read_all(H& handler, byte_view input, parse_options opts,
                                        parser_workspace work) {
    detail::reader<H> reader(handler, opts, work, input);
    return reader.consume(input, true);
}

/** Read a stable buffer with 64 internal frames.

    A complete prefix leaves the bytes after the first item untouched
    and outside the input budget.
    @tparam H Synchronous callback receiver.
    @param handler Receiver borrowed for this call.
    @param input Stable input consumed under the selected framing policy.
    @param opts Framing, validation policy and logical limits.
    @return Per-call consumption and status, or the first diagnostic.
*/
template <event_handler_for H>
[[nodiscard]] result<progress> read_all(H& handler, byte_view input, parse_options opts = {}) {
    // The reader writes each frame before it reads it; zeroing 64 frames, 3 KiB on a 64-bit
    // target, would cost every document.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
    std::array<parser_frame, 64> frames;
    return read_all(handler, input, opts, {frames});
}

/** Check the strict one-root document grammar with explicit frame storage.

    A limit or workspace failure leaves canonicality undetermined.
    @param input The complete read-only document.
    @param bounds Logical limits.
    @param work Frame storage disjoint from the source.
    @return Success only after consuming all input.
*/
[[nodiscard]] inline result<void> validate_canonical(byte_view input, limits bounds,
                                                     parser_workspace work) {
    auto discard = [](event const&) -> result<flow> { return flow::next; };
    auto const outcome = read_all(discard, input, parse_options{.limits = bounds}, work);
    if (!outcome) {
        return outcome.error();
    }
    return {};
}

/** Check the strict document grammar using up to 64 local frames and no heap.
 @param input Complete source to check.
 @param bounds Logical limits.
 @return Success after the final byte or a diagnostic.
*/
[[nodiscard]] inline result<void> validate_canonical(byte_view input, limits bounds = {}) {
    // The reader writes each frame before it reads it; zeroing 64 frames, 3 KiB on a 64-bit
    // target, would cost every document.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
    std::array<parser_frame, 64> frames;
    return validate_canonical(input, bounds, {frames});
}

}  // namespace webcpp::data_formats::bencode

#endif
