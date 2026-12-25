// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_DETAIL_SIZED_OUTPUT_HPP
#define WEBCPP_DATA_FORMATS_DETAIL_SIZED_OUTPUT_HPP

#include <webcpp/data_formats/config.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <webcpp/wire/output.hpp>

namespace webcpp::data_formats::detail {

/** A complete pass for counted containers in declaration order.

    Wire visits a finite schema and checks each range's advertised extent.
    A counted container needs no closing byte, so the only structural state
    here is the current depth. The format supplies token headers and leaf rules.
    @tparam Writing Copy bytes into a checked span instead of measuring them.
*/
template <bool Writing>
class sized_output {
    std::uint8_t* next_;
    std::size_t remaining_;
    std::size_t levels_;
    bool overflow_{};

protected:
    /** Limit the pass to the source budget and any supplied storage. */
    sized_output(std::size_t budget, std::size_t depth, std::span<std::uint8_t> out)
        : next_(out.data()),
          remaining_(Writing ? (std::min)(budget, out.size()) : budget),
          levels_(depth) {}

    /** Whether another container fits the depth budget. */
    [[nodiscard]] bool can_open() const noexcept { return levels_ != 0; }

    /** Enter one container. */
    bool open() noexcept {
        if (!can_open()) {
            return false;
        }
        --levels_;
        return true;
    }

    /** Distinguish a size refusal from an invalid source. */
    bool overflow() noexcept {
        overflow_ = true;
        return false;
    }

    /** Account for a whole span before accessing its destination. */
    bool put(std::span<std::byte const> bytes) noexcept {
        if (bytes.size() > remaining_) {
            return overflow();
        }
        remaining_ -= bytes.size();
        if constexpr (Writing) {
            if (!bytes.empty()) {
                std::memcpy(next_, bytes.data(), bytes.size());
                next_ += bytes.size();
            }
        }
        return true;
    }

public:
    /** Every key comes from the binding's checked schema. */
    using static_record_names =
        std::integral_constant<wire::key_order, wire::key_order::declaration>;
    /** Check the announced count before each element and at the end. */
    using verify_source_extent = void;

    /** Close a counted record. */
    bool end_record() noexcept {
        ++levels_;
        return true;
    }

    /** Close a counted array. */
    bool end_sequence() noexcept { return end_record(); }

    /** Close a counted map. */
    bool end_map() noexcept { return end_record(); }

    /** Run a checked pass. An empty optional delegates diagnostics to the native writer. */
    template <class Binding, class T, class Writer>
    static std::optional<std::size_t> run(T const& value, Writer writer) {
        auto const before = writer.remaining_;
        if (wire::write_direct<Binding>(value, writer)) {
            return before - writer.remaining_;
        }
        if constexpr (Writing) {
            return std::nullopt;
        } else {
            // The parentheses keep windows.h's max macro out.
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            return writer.overflow_ ? (std::numeric_limits<std::size_t>::max)() : 0;
        }
    }
};

}  // namespace webcpp::data_formats::detail

#endif  // WEBCPP_DATA_FORMATS_DETAIL_SIZED_OUTPUT_HPP
