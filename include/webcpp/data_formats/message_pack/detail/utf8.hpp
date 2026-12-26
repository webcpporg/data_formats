// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_DETAIL_UTF8_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_DETAIL_UTF8_HPP

#include <webcpp/data_formats/message_pack/config.hpp>

#include <webcpp/data_formats/detail/utf8.hpp>
#include <webcpp/data_formats/message_pack/types.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace webcpp::data_formats::message_pack::detail {

/** Check well-formed UTF-8 as RFC 3629 and Unicode 15 define it.
    @param text Bytes to check.
    @return True when every sequence is well formed.
*/
[[nodiscard]] constexpr bool valid_utf8(byte_view text) noexcept {
    return data_formats::detail::valid_utf8_units(text.data(), text.size());
}

/** An incremental UTF-8 checker for text that arrives in fragments.

    It accepts exactly the sequences valid_utf8 accepts, whatever the split
    points; finish() rejects a sequence cut at the end.
*/
class utf8_stream {
    std::uint8_t need_{};
    std::uint8_t low_ = 0x80;
    std::uint8_t high_ = 0xbf;

    // Check one byte against the sequence open before it.
    constexpr bool accept(std::uint8_t c) noexcept {
        if (need_ != 0u) {
            if (c < low_ || c > high_) {
                return false;
            }
            low_ = 0x80;
            high_ = 0xbf;
            --need_;
            return true;
        }
        if (c < 0x80) {
            return true;
        }
        auto const lead = data_formats::detail::lead_of(c);
        if (lead.length == 0) {
            return false;
        }
        need_ = static_cast<std::uint8_t>(lead.length - 1);
        low_ = lead.low;
        high_ = lead.high;
        return true;
    }

public:
    /** Check the next fragment.
        @param part Bytes that follow the previous fragment.
        @return False at the first ill-formed byte.
    */
    constexpr bool feed(byte_view part) noexcept {
        if !consteval {
            if (need_ == 0 && data_formats::detail::short_ascii(part.data(), part.size())) {
                return true;
            }
        }
        return std::ranges::all_of(
            part, [this](std::byte b) { return accept(std::to_integer<std::uint8_t>(b)); });
    }

    /** Whether the text ended on a sequence boundary.
        @return True when no sequence is open.
    */
    [[nodiscard]] constexpr bool finish() const noexcept { return need_ == 0; }
};

}  // namespace webcpp::data_formats::message_pack::detail

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_DETAIL_UTF8_HPP
