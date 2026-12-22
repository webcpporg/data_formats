// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_FORMAT_HPP
#define WEBCPP_DATA_FORMATS_CBOR_FORMAT_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <concepts>
#include <string_view>
#include <webcpp/data_formats/cbor/diagnostic.hpp>
#include <webcpp/data_formats/cbor/options.hpp>

namespace webcpp::data_formats::cbor {
/** Empty context for a value adapter that needs no explicit DOM storage. */
struct empty_context {};

namespace detail {
/** Identifies the library's configured format family without matching unrelated formats. */
struct format_identity {};
}  // namespace detail

/** A value-owned CBOR format with explicit runtime policy and storage context.
 @tparam Context Concrete copyable adapter context, independent of output allocation.
 @tparam Traits Fixed diagnostic and traversal capacities.
*/
template <class Context = empty_context, class Traits = default_traits>
struct basic_format {
    /** The concrete context type. */
    using context_type = Context;
    /** Fixed capacities preserved by every adapter. */
    using traits_type = Traits;
    /** The corresponding owned diagnostic type. */
    using diagnostic_type = basic_diagnostic<Traits>;
    /** Identity inherited by transparent format adapters. */
    using format_identity = detail::format_identity;
    /** Name required by the codecs format contract. */
    static constexpr std::string_view name = "cbor";
    /** Limits for each decoding traversal. */
    read_options reading{};
    /** Complete-validation policy before value materialization. */
    validation_options validation{};
    /** Encoding profile and output/string limits. */
    encode_options encoding{};
    /** Exclusive caller-owned deterministic-key storage. */
    encoding_workspace workspace{};
    /** Concrete DOM policy/storage, never inferred from the output allocator. */
    Context context{};

    /** Returns the context for this configured value conversion.
     @return The value-owned context by immutable reference.
    */
    [[nodiscard]] Context const& get_context() const noexcept { return context; }

    /** Returns this format's read policy.
     @return Limits for an independent decoding traversal.
    */
    [[nodiscard]] read_options const& read_settings() const noexcept { return reading; }

    /** Returns the selected complete-validation checks.
     @return Explicit syntax/semantic/profile policy.
    */
    [[nodiscard]] validation_options const& validation_settings() const noexcept {
        return validation;
    }

    /** Returns this format's encode policy.
     @return Profile and runtime output limits.
    */
    [[nodiscard]] encode_options const& encode_settings() const noexcept { return encoding; }

    /** Returns the caller's exclusive map-key arena.
     @return The borrowed writable key span.
    */
    [[nodiscard]] encoding_workspace key_workspace() const noexcept { return workspace; }

    /** Starts a public conversion; the unadapted format owns no operation collector. */
    void begin_operation() const noexcept {}

    /** Receives a native failure; the unadapted format collects nothing.
     @param diagnostic The complete native diagnostic before error-code reduction.
    */
    void report(diagnostic_type const& diagnostic) const noexcept { static_cast<void>(diagnostic); }
};

/** Default CBOR format, with optional context supplied by an explicit adapter. */
using format = basic_format<>;

/** A configured CBOR format preserving exact diagnostic and storage policy types.
 @tparam Format Candidate format or transparent format adapter.
*/
template <class Format>
concept configured_format = requires(Format const& value, Format::diagnostic_type error) {
    typename Format::traits_type;
    typename Format::context_type;
    requires std::same_as<typename Format::format_identity, detail::format_identity>;
    requires std::same_as<typename Format::diagnostic_type,
                          basic_diagnostic<typename Format::traits_type>>;
    { value.get_context() } -> std::same_as<typename Format::context_type const&>;
    { value.read_settings() } -> std::same_as<read_options const&>;
    { value.validation_settings() } -> std::same_as<validation_options const&>;
    { value.encode_settings() } -> std::same_as<encode_options const&>;
    { value.key_workspace() } -> std::same_as<encoding_workspace>;
    { value.begin_operation() } noexcept -> std::same_as<void>;
    { value.report(error) } noexcept -> std::same_as<void>;
};
}  // namespace webcpp::data_formats::cbor
#endif  // WEBCPP_DATA_FORMATS_CBOR_FORMAT_HPP
