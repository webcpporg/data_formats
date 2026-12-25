// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_DETAIL_COMPLETE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_DETAIL_COMPLETE_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/adapters/wire/binding.hpp>
#include <webcpp/data_formats/cbor/detail/utf8.hpp>
#include <webcpp/data_formats/cbor/encoder.hpp>
#include <webcpp/data_formats/cbor/options.hpp>
#include <webcpp/data_formats/cbor/sink.hpp>

#include <array>
#include <concepts>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::cbor::adapters::detail {

/** General-profile output of one complete Wire root.

    A complete typed traversal balances containers, supplies only whole strings
    and never emits a tag. Only lengths and error positions need runtime state.
    The regular encoder still owns deterministic key capture and arbitrary events.
*/
template <class Traits, class Sink>
class complete_encoder {
    /** Counting never constructs headers or writes to a sink. */
    static constexpr bool counting = std::same_as<Sink, basic_counting_sink<Traits>>;

    /** Current item and expected length of a typed array or map. */
    struct frame {
        /** The location of the next child. */
        path_component next{};
        /** Empty denotes an indefinite container. */
        std::optional<std::size_t> expected{};
    };

    /** Output lives for this synchronous traversal. */
    Sink& sink_;
    /** Limits validated before admitting the root. */
    encode_options const& options_;
    /** Container limit with the fixed default resolved. */
    std::size_t max_depth_;
    /** Open containers in root order. */
    std::array<frame, Traits::max_depth> stack_{};
    /** Occupied prefix of the stack. */
    std::size_t depth_{};
    /** Encoded size of this root, excluding any destination prefix. */
    std::size_t written_{};
    /** Construct the full path only after a refusal. */
    std::optional<basic_diagnostic<Traits>> failure_{};

    /** A direct traversal returns immediately on the first failed operation. */
    bool fail(errc code, error_stage stage = error_stage::resource) {
        failure_ = cbor::detail::failure<Traits>(code, stage);
        for (std::size_t i = 0; i < depth_; ++i) {
            failure_->append(stack_[i].next);
        }
        return false;
    }

    /** Validate range sizes before accepting an element or a key. */
    bool available() {
        if (depth_ != 0) {
            auto const& current = stack_[depth_ - 1];
            if (current.expected && current.next.index == *current.expected) {
                return fail(errc::invalid_state, error_stage::output);
            }
        }
        return true;
    }

    /** Advance the parent's path only after successful delivery. */
    bool advance() {
        if (depth_ != 0) {
            auto& next = stack_[depth_ - 1].next;
            if (next.kind == path_kind::map_key) {
                next.kind = path_kind::map_value;
            } else {
                if (next.index == UINT64_MAX) {
                    return fail(errc::size_limit);
                }
                if (next.kind == path_kind::map_value) {
                    next.kind = path_kind::map_key;
                }
                ++next.index;
            }
        }
        return true;
    }

    /** Charge the same output limit for writes and size requests. */
    bool count(std::size_t n) {
        if (n > options_.max_output_bytes - written_) {
            return fail(errc::size_limit);
        }
        written_ += n;
        return true;
    }

    /** Deliver bytes only to a span or a growing vector. */
    bool emit(bytes_view bytes) {
        if (!count(bytes.size())) {
            return false;
        }
        if constexpr (!counting) {
            auto const result = sink_.write(bytes);
            if (!result) {
                return result.error().code == errc::size_limit
                           ? fail(errc::size_limit)
                           : fail(errc::output_too_small, error_stage::output);
            }
        }
        return true;
    }

    /** Select width calculation or actual header encoding at compile time. */
    bool head(std::uint8_t major, std::uint64_t value) {
        if constexpr (counting) {
            return count(cbor::detail::head_size(value));
        } else {
            return emit(cbor::detail::encoded_head(major, value).data());
        }
    }

    /** Emit an indefinite start or break byte. */
    bool marker(std::uint8_t byte) { return emit({&byte, 1}); }

    /** Accept a declared length only within the configured depth. */
    bool open(std::uint8_t major, std::optional<std::size_t> size) {
        if (!available()) {
            return false;
        }
        if (depth_ >= max_depth_) {
            return fail(errc::depth_limit);
        }
        if (!(size ? head(major, *size) : marker(major == 4 ? 0x9f : 0xbf))) {
            return false;
        }
        auto const kind = major == 4 ? path_kind::array_element : path_kind::map_key;
        stack_[depth_++] = {{kind, 0}, size};
        return true;
    }

    /** Wire balances the shape. Verify the declared length as the encoder does. */
    bool close() {
        auto const& current = stack_[depth_ - 1];
        if (current.expected && current.next.index != *current.expected) {
            return fail(errc::invalid_state, error_stage::output);
        }
        if (!current.expected && !marker(0xff)) {
            return false;
        }
        --depth_;
        return advance();
    }

    /** Keep the same order of header, UTF-8, payload limit and final scalar checks. */
    template <bool Validate>
    bool string(std::uint8_t major, bytes_view value) {
        if (!available()) {
            return false;
        }
        if (value.size() > options_.max_string_bytes) {
            return fail(errc::size_limit);
        }
        if (!head(major, value.size())) {
            return false;
        }
        if constexpr (Validate) {
            cbor::detail::utf8_state utf8;
            if (utf8.push_span(value) != value.size()) {
                return fail(errc::invalid_utf8, error_stage::text);
            }
            if (!emit(value)) {
                return false;
            }
            if (!utf8.complete()) {
                return fail(errc::invalid_utf8, error_stage::text);
            }
        } else if (!emit(value)) {
            return false;
        }
        return advance();
    }

public:
    /** Bind a private sink to one root. */
    complete_encoder(Sink& sink, encode_options const& options)
        : sink_(sink), options_(options), max_depth_(cbor::detail::depth_limit<Traits>(options)) {}

    /** Run the shared typed mapping once. */
    template <wire_source T>
    basic_result<std::size_t, Traits> encode(T const& source) {
        if (!cbor::detail::supported_limits<Traits>(options_)) {
            return cbor::detail::failure<Traits>(errc::invalid_options, error_stage::resource);
        }
        wire_writer<complete_encoder, bool> writer{*this};
        if (!wire::write_direct<wire_binding>(source, writer)) {
            if (failure_) {
                return *failure_;
            }
            return cbor::detail::failure<Traits>(errc::invalid_state, error_stage::output);
        }
        return written_;
    }

    /** Record fields follow declaration order, map entries follow their source. */
    static constexpr encoding_profile profile() noexcept { return encoding_profile::general; }

    /** Open a definite array. */
    bool begin_array(std::size_t n) { return open(4, n); }

    /** Open an unsized array. */
    bool begin_array(indefinite_t /*selector*/) { return open(4, std::nullopt); }

    /** Close an array. */
    bool end_array() { return close(); }

    /** Open a definite map. */
    bool begin_map(std::size_t n) { return open(5, n); }

    /** Open an unsized map. */
    bool begin_map(indefinite_t /*selector*/) { return open(5, std::nullopt); }

    /** Close a map. */
    bool end_map() { return close(); }

    /** Wire checked this name during schema resolution. */
    bool record_key(std::string_view name) {
        return string<false>(3, {reinterpret_cast<std::uint8_t const*>(name.data()), name.size()});
    }

    /** Dynamic keys and text values always pass through UTF-8 validation. */
    bool text(std::string_view value) {
        return string<true>(3, {reinterpret_cast<std::uint8_t const*>(value.data()), value.size()});
    }

    /** Preserve arbitrary binary payloads. */
    bool bytes(bytes_view value) { return string<false>(2, value); }

    /** Encode the nonnegative argument. */
    bool unsigned_integer(std::uint64_t value) {
        return available() && head(0, value) && advance();
    }

    /** Encode the magnitude minus one. */
    bool negative_integer(std::uint64_t value) {
        return available() && head(1, value) && advance();
    }

    /** Emit the boolean simple value. */
    bool boolean(bool value) { return available() && marker(value ? 0xf5 : 0xf4) && advance(); }

    /** Wire supplies an exact binary32 or binary64 payload. */
    bool floating_point(float_bits value) {
        if constexpr (counting) {
            return available() && count(value.width == float_width::binary32 ? 5 : 9) && advance();
        } else {
            return available() && emit(cbor::detail::encoded_head(value).data()) && advance();
        }
    }
};

}  // namespace webcpp::data_formats::cbor::adapters::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_WIRE_DETAIL_COMPLETE_HPP
