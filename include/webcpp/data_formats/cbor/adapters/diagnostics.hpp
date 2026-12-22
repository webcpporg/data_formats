// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_DIAGNOSTICS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_DIAGNOSTICS_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <utility>
#include <webcpp/data_formats/cbor/format.hpp>

namespace webcpp::data_formats::cbor::adapters {
/** Collects a complete native diagnostic before the codecs bridge reduces it to error_code.

 The collector must outlive the adapter and must not serve concurrent conversions.
 @tparam Format The concrete CBOR format, including context adapters.
*/
template <configured_format Format>
class diagnostic_adapter {
    /** Value-owned underlying configuration. */
    Format base_;
    /** Explicit caller-owned collector of the identical traits diagnostic type. */
    std::optional<typename Format::diagnostic_type>* output_;

public:
    /** Unchanged context type. */
    using context_type = Format::context_type;
    /** Unchanged fixed capacities. */
    using traits_type = Format::traits_type;
    /** Unchanged owned diagnostic type. */
    using diagnostic_type = Format::diagnostic_type;
    /** Transparent CBOR family identity. */
    using format_identity = Format::format_identity;
    /** The underlying format name. */
    static constexpr auto name = Format::name;

    /** Binds a format and explicit operation collector.
     @param format The underlying configured format.
     @param output Caller-owned collector, with exactly matching diagnostic capacity.
    */
    diagnostic_adapter(Format format, std::optional<diagnostic_type>& output)
        : base_(std::move(format)), output_(&output) {}

    /** Forwards the underlying concrete value context.
     @return The original context by immutable reference.
    */
    [[nodiscard]] context_type const& get_context() const noexcept { return base_.get_context(); }

    /** Forwards read policy.
     @return The underlying runtime limits.
    */
    [[nodiscard]] read_options const& read_settings() const noexcept {
        return base_.read_settings();
    }

    /** Forwards validation policy.
     @return The underlying selected checks.
    */
    [[nodiscard]] validation_options const& validation_settings() const noexcept {
        return base_.validation_settings();
    }

    /** Forwards encode policy.
     @return The underlying profile and output limits.
    */
    [[nodiscard]] encode_options const& encode_settings() const noexcept {
        return base_.encode_settings();
    }

    /** Forwards the exclusive map-key workspace.
     @return The caller-owned key storage.
    */
    [[nodiscard]] encoding_workspace key_workspace() const noexcept {
        return base_.key_workspace();
    }

    /** Clears this collector once at public operation entry and forwards entry once. */
    void begin_operation() const noexcept {
        output_->reset();
        base_.begin_operation();
    }

    /** Copies a native failure before error-code reduction and forwards it to nested collectors.
     @param diagnostic Complete owned native failure.
    */
    void report(diagnostic_type const& diagnostic) const noexcept {
        *output_ = diagnostic;
        base_.report(diagnostic);
    }
};

/** Adds native diagnostics to codecs conversions without allocation.
 @tparam Format The concrete CBOR format preserving its traits.
 @param format The underlying format by value.
 @param output Collector with exactly the format's diagnostic type.
 @return A diagnostic adapter; standalone size queries leave the collector untouched.
*/
template <configured_format Format>
auto with_diagnostics(Format format, std::optional<typename Format::diagnostic_type>& output) {
    return diagnostic_adapter<Format>(std::move(format), output);
}
}  // namespace webcpp::data_formats::cbor::adapters
#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_DIAGNOSTICS_HPP
