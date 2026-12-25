// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_UTF8_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_UTF8_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <bit>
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

    /** The top bit of every byte of a word. */
    static constexpr std::uint64_t high_bits = 0x8080808080808080ULL;
    /** The lowest bit of every byte of a word; its multiples repeat one value in every byte. */
    static constexpr std::uint64_t each_byte = 0x0101010101010101ULL;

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

    /** Reads eight bytes as a word whose lowest byte is the first one. */
    [[nodiscard]] static std::uint64_t word_at(std::uint8_t const* from) noexcept {
        std::uint64_t word{};
        std::memcpy(&word, from, sizeof(word));
        return std::endian::native == std::endian::little ? word : std::byteswap(word);
    }

    /** Reads four bytes as the low half of a word whose lowest byte is the first one. */
    [[nodiscard]] static std::uint64_t half_at(std::uint8_t const* from) noexcept {
        std::uint32_t half{};
        std::memcpy(&half, from, sizeof(half));
        return std::endian::native == std::endian::little ? half : std::byteswap(half);
    }

    /** Reads fewer than eight bytes as a word padded with zero bytes after the last one.
        Two loads that may overlap replace a loop over the bytes, and nothing outside
        the count is read.
    */
    [[nodiscard]] static std::uint64_t rest_at(std::uint8_t const* from,
                                               std::size_t count) noexcept {
        if (count >= 4) {
            return half_at(from) | (half_at(from + count - 4) << (8 * (count - 4)));
        }
        if (count == 0) {
            return 0;
        }
        // One, two or three bytes: the first, the middle and the last cover all of them.
        return std::uint64_t{from[0]} | (std::uint64_t{from[count / 2]} << (8 * (count / 2))) |
               (std::uint64_t{from[count - 1]} << (8 * (count - 1)));
    }

    /** Whether the last bytes of a fragment, fewer than eight, are ASCII.
        The loads may reach back over earlier bytes of the fragment: a byte there
        that is not ASCII only sends the rest to the slower path.
    */
    [[nodiscard]] static bool ascii_rest(std::uint8_t const* data, std::size_t size) noexcept {
        if (size >= 8) {
            return (word_at(data + size - 8) & high_bits) == 0;
        }
        if (size >= 4) {
            return ((half_at(data) | half_at(data + size - 4)) & high_bits) == 0;
        }
        return size == 0 ||
               ((static_cast<unsigned>(data[0]) | data[size / 2] | data[size - 1]) & 0x80U) == 0;
    }

    /** Skips ASCII from a code point boundary: 32 bytes, eight bytes, then one rest at a time.
        @return size when everything from position on is ASCII, otherwise the start of
        the first word, or of the rest, that holds another byte.
    */
    [[nodiscard]] static std::size_t ascii_end(std::uint8_t const* data, std::size_t position,
                                               std::size_t size) noexcept {
        while (size - position >= 32) {
            std::array<std::uint64_t, 4> words{};
            std::memcpy(words.data(), data + position, sizeof(words));
            if (((words[0] | words[1] | words[2] | words[3]) & high_bits) != 0) {
                break;
            }
            position += 32;
        }
        while (size - position >= 8 && (word_at(data + position) & high_bits) == 0) {
            position += 8;
        }
        return size - position < 8 && ascii_rest(data, size) ? size : position;
    }

    /** Marks the bytes of a word at which push would fail, eight state steps at once.

        Each byte is judged against the three bytes before it, exactly as the
        state machine does one byte at a time: a continuation byte must follow
        C2..F4 as often as that lead byte asks for and nowhere else, C0, C1 and
        F5..FF start nothing, and the byte after E0, ED, F0 and F4 has narrower
        bounds (no overlong form, no surrogate, nothing above U+10FFFF). The
        marks are exact up to the first failing byte and meaningless after it.
        A zero byte is ASCII, so padding marks a scalar that the end cuts.
        @param word Eight bytes, the first one lowest.
        @param before The eight bytes before them, or zero at a code point boundary.
        @return The top bit of every failing byte.
    */
    [[nodiscard]] static std::uint64_t faults(std::uint64_t word, std::uint64_t before) noexcept {
        // The byte one, two and three places before each byte.
        auto const one_back = (word << 8U) | (before >> 56U);
        auto const two_back = (word << 16U) | (before >> 48U);
        auto const three_back = (word << 24U) | (before >> 40U);
        // In the top bit of each byte: 11xxxxxx, 111xxxxx and 1111xxxx one place back.
        auto const after_two = one_back & (one_back << 1U);
        auto const after_three = after_two & (one_back << 2U);
        auto const after_four = after_three & (one_back << 3U);
        // A continuation byte is owed one place after C0..FF, two after E0..FF, three after F0..FF.
        auto const owed =
            after_two | (two_back & (two_back << 1U) & (two_back << 2U)) |
            (three_back & (three_back << 1U) & (three_back << 2U) & (three_back << 3U));
        auto const continuation = word & ~(word << 1U);
        // Adding to the low seven bits of a byte never carries into the next byte, and
        // sets the top bit from a threshold on: 0x42 for C2, 0x75 for F5.
        auto const low = word & (each_byte * 0x7f);
        auto const lead_c0_c1 = word & (word << 1U) & ~(low + (each_byte * (0x80 - 0x42)));
        auto const lead_f5_ff = word & (low + (each_byte * (0x80 - 0x75)));
        // After a three byte lead: its low four bits, then bit 5 of this byte.
        // 0 is E0 with 80..9F (overlong), 27 is ED with A0..BF (a surrogate).
        auto const third = ((one_back & (each_byte * 0x0f)) << 1U) | ((word >> 5U) & each_byte);
        auto const bad_third =
            (after_three & ~after_four) &
            ~((third + (each_byte * 0x7f)) & ((third ^ (each_byte * 27)) + (each_byte * 0x7f)));
        // After a four byte lead: its low three bits, then bits 5 and 4 of this byte.
        // 0 is F0 with 80..8F (overlong), 17 and more is F4 with 90..BF or F5..F7 (too large).
        auto const fourth =
            ((one_back & (each_byte * 0x07)) << 2U) | ((word >> 4U) & (each_byte * 0x03));
        auto const bad_fourth =
            after_four & (~(fourth + (each_byte * 0x7f)) | (fourth + (each_byte * (0x80 - 17))));
        return ((owed ^ continuation) | lead_c0_c1 | lead_f5_ff | bad_third | bad_fourth) &
               high_bits;
    }

    /** Steps back from the end of accepted bytes to the lead byte of a scalar they leave open.
        @param data The fragment.
        @param begin The code point boundary the accepted bytes started at.
        @param position One past the accepted bytes.
        @return The start of the open scalar, or position when the bytes end on a boundary.
    */
    [[nodiscard]] static std::size_t scalar_start(std::uint8_t const* data, std::size_t begin,
                                                  std::size_t position) noexcept {
        auto const accepted = position - begin;
        if (accepted >= 1 && data[position - 1] >= 0xc0) {
            return position - 1;
        }
        if (accepted >= 2 && data[position - 2] >= 0xe0) {
            return position - 2;
        }
        if (accepted >= 3 && data[position - 3] >= 0xf0) {
            return position - 3;
        }
        return position;
    }

    /** Validates the rest of a fragment from a code point boundary, eight state steps at once.

        Every word is judged by faults, a rest shorter than a word as one word
        padded with zeros. Only the first word with a fault goes back to push,
        from the start of its scalar: push finds the invalid byte, or leaves
        the scalar that the end of the fragment cuts.
        @param data The fragment.
        @param position A code point boundary; the state is complete.
        @param size Bytes in the fragment.
        @return The index of the first invalid byte, or size.
    */
    [[nodiscard]] std::size_t push_words(std::uint8_t const* data, std::size_t position,
                                         std::size_t size) noexcept {
        auto const begin = position;
        // The word before the current one; zero after ASCII, which owes nothing.
        std::uint64_t before = 0;
        for (;;) {
            auto const rest = size - position;
            auto const word = rest >= 8 ? word_at(data + position) : rest_at(data + position, rest);
            if (faults(word, before) != 0) {
                break;
            }
            if (rest < 8) {
                return size;
            }
            position += 8;
            before = word;
            if ((word & high_bits) == 0) {
                position = ascii_end(data, position, size);
                if (position == size) {
                    return size;
                }
                before = 0;
            }
        }
        position = scalar_start(data, begin, position);
        while (position != size && push(data[position])) {
            ++position;
        }
        return position;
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

        The result and the state left behind are those of push applied to each
        byte in turn. A scalar split by the previous fragment is finished byte
        by byte under its original continuation checks. From a code point
        boundary ASCII is skipped in words, and the first other byte sends
        the rest of the fragment to push_words.
    */
    [[nodiscard]] std::size_t push_span(std::span<std::uint8_t const> bytes) noexcept {
        auto const* const data = bytes.data();
        auto const size = bytes.size();
        std::size_t position = 0;
        while (remaining_ != 0 && position != size && push(data[position])) {
            ++position;
        }
        if (!complete()) {
            return position;
        }
        position = ascii_end(data, position, size);
        return position == size ? size : push_words(data, position, size);
    }

    /** Reports a complete valid chunk, including an empty one. */
    [[nodiscard]] bool complete() const noexcept { return !invalid_ && remaining_ == 0; }
};

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_UTF8_HPP
