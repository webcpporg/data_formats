// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_UTF8_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_UTF8_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace webcpp::data_formats::cbor::detail {

/** Incrementally recognizes RFC 3629 UTF-8 without retaining payload bytes. */
class utf8_state {
    /** Continuation bytes still needed by the current scalar. */
    unsigned remaining_{};
    /** Minimum permitted next continuation byte. */
    std::uint8_t minimum_ = 0x80;
    /** Maximum permitted next continuation byte. */
    std::uint8_t maximum_ = 0xbf;
    /** Sticky rejection within this encoded text chunk. */
    bool invalid_{};

    /** Starts a multibyte scalar and constrains its first continuation. */
    bool start(std::uint8_t byte) noexcept {
        if (byte >= 0xc2 && byte <= 0xdf) {
            remaining_ = 1;
            return true;
        }
        if (byte >= 0xe0 && byte <= 0xef) {
            remaining_ = 2;
            minimum_ = byte == 0xe0 ? 0xa0 : 0x80;
            maximum_ = byte == 0xed ? 0x9f : 0xbf;
            return true;
        }
        if (byte >= 0xf0 && byte <= 0xf4) {
            remaining_ = 3;
            minimum_ = byte == 0xf0 ? 0x90 : 0x80;
            maximum_ = byte == 0xf4 ? 0x8f : 0xbf;
            return true;
        }
        invalid_ = true;
        return false;
    }

public:
    /** Accepts one byte or preserves a sticky invalid state. */
    bool push(std::uint8_t byte) noexcept {
        if (invalid_) {
            return false;
        }
        if (remaining_ == 0) {
            return byte <= 0x7f || start(byte);
        }
        if (byte < minimum_ || byte > maximum_) {
            invalid_ = true;
            return false;
        }
        --remaining_;
        minimum_ = 0x80;
        maximum_ = 0xbf;
        return true;
    }

    /** Validate a contiguous fragment, returning the index of the first invalid byte.
        A leading ASCII run can skip whole words only at a code point boundary.
        A split scalar still requires the original continuation checks.
    */
    [[nodiscard]] std::size_t push_span(std::span<std::uint8_t const> bytes) noexcept {
        std::size_t position = 0;
        if (complete()) {
            while (bytes.size() - position >= sizeof(std::uint64_t)) {
                std::uint64_t word{};
                std::memcpy(&word, bytes.data() + position, sizeof(word));
                if ((word & 0x8080808080808080ULL) != 0) {
                    break;
                }
                position += sizeof(word);
            }
        }
        while (position != bytes.size() && push(bytes[position])) {
            ++position;
        }
        return position;
    }

    /** Reports a complete valid chunk, including an empty one. */
    [[nodiscard]] bool complete() const noexcept { return !invalid_ && remaining_ == 0; }
};

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_UTF8_HPP
