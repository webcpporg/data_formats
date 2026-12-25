// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_DETAIL_COMPACT_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_DETAIL_COMPACT_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/config.hpp>
#include <webcpp/data_formats/cbor/detail/head.hpp>
#include <webcpp/data_formats/cbor/detail/profile.hpp>
#include <webcpp/data_formats/cbor/detail/utf8.hpp>
#include <webcpp/data_formats/cbor/options.hpp>
#include <webcpp/wire/output.hpp>

namespace webcpp::data_formats::cbor::adapters::detail {

/** One validated schema name, with its definite text head. */
template <class Layout, std::size_t Index>
inline constexpr auto encoded_name = [] {
    constexpr auto name = Layout::declared[Index];
    std::array<std::uint8_t, cbor::detail::head_size(name.size()) + name.size()> result{};
    std::size_t at = 0;
    cbor::detail::with_head(3, name.size(), [&](auto const& head) {
        for (auto const byte : head) {
            result[at++] = byte;
        }
    });
    for (char const c : name) {
        result[at++] = static_cast<std::uint8_t>(c);
    }
    return result;
}();

/** Verify the Wire permutation against the actual encoded text keys.
    Preferred text heads grow monotonically with length, so both profiles
    select the same permutation. Compare adjacent encoded bytes at compile time.
*/
template <class Layout, std::size_t... I>
consteval bool verify_ordered_names(std::index_sequence<I...> /*indices*/) {
    constexpr std::array<std::span<std::uint8_t const>, sizeof...(I)> keys{
        encoded_name<Layout, I>...};
    constexpr auto const& order = Layout::permutation(wire::key_order::length_first);
    for (std::size_t i = 1; i < keys.size(); ++i) {
        auto const a = keys[order[i - 1]];
        auto const b = keys[order[i]];
        if (a.size() > b.size() || !std::ranges::lexicographical_compare(a, b)) {
            return false;
        }
    }
    return true;
}

/** Check the encoded permutation once per layout. */
template <class Layout>
inline constexpr bool ordered_names =
    verify_ordered_names<Layout>(std::make_index_sequence<Layout::count>{});

/** Synchronous typed output to the count or the preflighted span only.
    Wire owns all schema traversal. The original encoder reports refusals.
*/
template <bool Writing, std::size_t Depth, bool Ordered>
class compact_output {
    /** Conversion limits. */
    encode_options const& options_;
    /** Remaining destination for a writing pass. */
    std::uint8_t* next_;
    /** Smaller of the output limit and the span size. */
    std::size_t left_;
    /** Maximum permitted nesting. */
    std::size_t limit_;
    /** Number of open definite containers. */
    std::size_t depth_{};

    /** General containers need a break flag. Ordered ones retain the last key length. */
    std::array<std::conditional_t<Ordered, std::size_t, bool>, Depth> frames_;
    /** Capacity of the key workspace supplied by the caller. */
    std::size_t capacity_;
    /** Simultaneous key bytes, including those of every enclosing map. */
    std::size_t held_{};
    /** A dynamic key is a single leaf. Its head and payload may fail separately. */
    bool capturing_{};

    /** Replace the preceding key after both encodings have fit simultaneously. */
    void finish_key(std::size_t size) {
        auto& previous = frames_[depth_ - 1];
        held_ -= previous;
        previous = size;
    }

    /** The size API distinguishes a size limit from every other refusal. */
    bool limited_{};

    /** Remember a size refusal without allocating a full diagnostic. */
    bool size_failure() {
        limited_ = true;
        return false;
    }

    /** Check the string limit before the header and before touching the payload. */
    bool fits(std::size_t length) { return length <= options_.max_string_bytes || size_failure(); }

    /** Test the remaining budget before touching storage. */
    template <class Bytes>
    bool put(Bytes const& b) {
        if (b.size() > left_) {
            return size_failure();
        }
        if constexpr (Ordered) {
            if (capturing_) {
                if (!cbor::detail::key_fits(b.size(), capacity_, held_)) {
                    return false;
                }
                held_ += b.size();
            }
        }
        left_ -= b.size();
        if constexpr (Writing) {
            if (!b.empty()) {
                std::memcpy(next_, b.data(), b.size());
                next_ += b.size();
            }
        }
        return true;
    }

    /** Emit the preferred argument width. */
    bool head(std::uint8_t major, std::uint64_t argument) {
        return cbor::detail::with_head(major, argument,
                                       [this](auto const& b) { return this->put(b); });
    }

    /** An unsized range starts with a single indefinite marker. */
    bool open(std::uint8_t major, std::optional<std::size_t> size) {
        if (depth_ == limit_) {
            return false;
        }
        if constexpr (Ordered) {
            if (!size || !head(major, *size)) {
                return false;
            }
            frames_[depth_++] = 0;
            return true;
        } else {
            auto const marker = static_cast<std::uint8_t>(major == 4 ? 0x9f : 0xbf);
            if (!(size ? head(major, *size) : put(std::array{marker}))) {
                return false;
            }
            frames_[depth_++] = !size;
            return true;
        }
    }

public:
    /** No storage is needed for a validating count. */
    compact_output(encode_options const& options, std::uint8_t* dest, std::size_t budget,
                   std::size_t max_depth, std::size_t capacity)
        : options_(options), next_(dest), left_(budget), limit_(max_depth), capacity_(capacity) {}

    /** Remaining bytes in the pass. */
    [[nodiscard]] std::size_t left() const noexcept { return left_; }

    /** The silent size path encodes a refusal as zero or the size sentinel. */
    [[nodiscard]] std::size_t refusal() const noexcept { return limited_ ? SIZE_MAX : 0; }

    /** Opt in to compile-time record names. */
    using static_record_names =
        std::integral_constant<wire::key_order, Ordered ? wire::key_order::length_first
                                                        : wire::key_order::declaration>;
    /** Require a strict ordering for sorted dynamic keys. */
    using verify_source_order = void;
    /** Have Wire confirm the size announced by a sized range. */
    using verify_source_extent = void;

    /** Start a map of schema members. */
    bool begin_record(std::size_t size) { return open(5, size); }

    /** Finish a record. */
    bool end_record() {
        --depth_;
        if constexpr (Ordered) {
            held_ -= frames_[depth_];
            return true;
        } else {
            return !frames_[depth_] || put(std::array<std::uint8_t, 1>{0xff});
        }
    }

    /** Emit one schema key known to be valid at compile time. */
    template <class Layout, std::size_t Index>
    bool static_field() {
        constexpr auto length = Layout::declared[Index].size();
        constexpr auto const& key = encoded_name<Layout, Index>;
        if (!fits(length)) {
            return false;
        }
        if constexpr (Ordered) {
            static_assert(ordered_names<Layout>);
            // Match head-before-payload error precedence without copying static keys.
            constexpr auto header = key.size() - length;
            if (header > left_) {
                return size_failure();
            }
            if (!cbor::detail::key_fits(header, capacity_, held_)) {
                return false;
            }
            if (key.size() > left_) {
                return size_failure();
            }
            if (!cbor::detail::key_fits(key.size(), capacity_, held_)) {
                return false;
            }
            held_ += key.size();
            finish_key(key.size());
        }
        return put(key);
    }

    /** Ordinary key fallback. */
    bool field(std::string_view key) { return text(key); }

    /** Start an array. */
    bool begin_sequence(std::optional<std::size_t> n) { return open(4, n); }

    /** Complete an array. */
    bool end_sequence() { return end_record(); }

    /** Start a dynamic map. */
    bool begin_map(std::optional<std::size_t> n) { return open(5, n); }

    /** Complete a dynamic map. */
    bool end_map() { return end_record(); }

    /** Use the binding's comparison for sorting and duplicate detection. */
    template <class K>
    [[nodiscard]] bool map_key_less(K const& a, K const& b) const noexcept
        requires Ordered
    {
        return encoded_less(a, b, options_.profile);
    }

    /** Submit a runtime key just like a runtime value. */
    template <class K>
    bool map_key(K const& key) {
        if constexpr (Ordered) {
            auto const start = held_;
            capturing_ = true;
            if (!leaf(key)) {
                return false;
            }
            capturing_ = false;
            finish_key(held_ - start);
            return true;
        } else {
            return leaf(key);
        }
    }

    /** Keep the single Wire binding for all scalar types. */
    template <class T>
    bool leaf(T const& v) {
        return wire_writer<compact_output, bool>{*this}.leaf(v);
    }

    /** Encode a nonnegative integer. */
    bool unsigned_integer(std::uint64_t n) { return head(0, n); }

    /** Encode minus one minus the integer. */
    bool negative_integer(std::uint64_t n) { return head(1, n); }

    /** Emit a simple boolean. */
    bool boolean(bool v) { return head(7, v ? 21 : 20); }

    /** Preserve the input bit pattern in the general profile. */
    bool floating_point(float_bits v) {
        if constexpr (Ordered) {
            v = cbor::detail::preferred_float(v);
        }
        return cbor::detail::with_float(v, [this](auto const& b) { return this->put(b); });
    }

    /** Copy arbitrary bytes. */
    bool bytes(bytes_view v) { return fits(v.size()) && head(2, v.size()) && put(v); }

    /** Validate every runtime text in both passes. */
    bool text(std::string_view v) {
        bytes_view const b(reinterpret_cast<std::uint8_t const*>(v.data()), v.size());
        cbor::detail::utf8_state state;
        return fits(b.size()) && head(3, b.size()) && state.push_span(b) == b.size() && put(b) &&
               state.complete();
    }
};

/** Attempt a validating count or the subsequent bounded write. */
template <bool Writing, bool Ordered, class Traits, wire_source T>
std::optional<std::size_t> compact_root(T const& source, encode_options const& options,
                                        encoding_workspace workspace, writable_bytes out) {
    auto const depth = cbor::detail::depth_limit<Traits>(options);
    auto const budget =
        Writing ? (std::min)(options.max_output_bytes, out.size()) : options.max_output_bytes;
    compact_output<Writing, Traits::max_depth, Ordered> writer(options, out.data(), budget, depth,
                                                               workspace.key_bytes.size());
    if (!wire::write_direct<wire_binding>(source, writer)) {
        if constexpr (!Writing) {
            return writer.refusal();
        } else {
            return std::nullopt;
        }
    }
    return budget - writer.left();
}

/** Select the static key policy once for the entire root. */
template <bool Writing, class Format, wire_source T>
std::optional<std::size_t> compact_pass(Format const& format, T const& source,
                                        writable_bytes out = {}) {
    using traits = Format::traits_type;
    auto const& options = format.encode_settings();
    if (!cbor::detail::supported_limits<traits>(options)) {
        return std::nullopt;
    }
    if (options.profile == encoding_profile::general) {
        return compact_root<Writing, false, traits>(source, options, {}, out);
    }
    if (options.profile == encoding_profile::rfc8949_core_deterministic ||
        options.profile == encoding_profile::rfc8949_length_first) {
        return compact_root<Writing, true, traits>(source, options, format.key_workspace(), out);
    }
    return std::nullopt;
}
}  // namespace webcpp::data_formats::cbor::adapters::detail
#endif
