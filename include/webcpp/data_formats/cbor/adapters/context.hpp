// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_CONTEXT_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_CONTEXT_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <utility>
#include <webcpp/data_formats/cbor/format.hpp>

namespace webcpp::data_formats::cbor::adapters {
/** A transparent format adapter replacing only the value storage/mapping context.
 @tparam Format The underlying CBOR format, including diagnostic adapters.
 @tparam Context Concrete copyable context for value adaptation.
*/
template <configured_format Format, class Context>
class context_adapter {
    /** Underlying policy and any diagnostic collector bindings. */
    Format base_;
    /** Explicit context, owned by value. */
    Context context_;

public:
    /** The replaced context type. */
    using context_type = Context;
    /** Unchanged fixed capacities. */
    using traits_type = Format::traits_type;
    /** Unchanged owned diagnostic type. */
    using diagnostic_type = Format::diagnostic_type;
    /** Transparent CBOR family identity. */
    using format_identity = Format::format_identity;
    /** The underlying format name. */
    static constexpr auto name = Format::name;

    /** Binds a value-owned format and context.
     @param format The underlying configured format.
     @param context The replacement storage/mapping context.
    */
    context_adapter(Format format, Context context)
        : base_(std::move(format)), context_(std::move(context)) {}

    /** Returns the explicit replacement context.
     @return The concrete context by immutable reference.
    */
    [[nodiscard]] Context const& get_context() const noexcept { return context_; }

    /** Forwards the unchanged read policy.
     @return The underlying runtime limits.
    */
    [[nodiscard]] read_options const& read_settings() const noexcept {
        return base_.read_settings();
    }

    /** Forwards the unchanged validation policy.
     @return The underlying selected checks.
    */
    [[nodiscard]] validation_options const& validation_settings() const noexcept {
        return base_.validation_settings();
    }

    /** Forwards the unchanged encode policy.
     @return The underlying profile and limits.
    */
    [[nodiscard]] encode_options const& encode_settings() const noexcept {
        return base_.encode_settings();
    }

    /** Forwards the caller-owned key workspace.
     @return The underlying exclusive key span.
    */
    [[nodiscard]] encoding_workspace key_workspace() const noexcept {
        return base_.key_workspace();
    }

    /** Forwards public operation entry once, including underlying diagnostic collectors. */
    void begin_operation() const noexcept { base_.begin_operation(); }

    /** Forwards the unchanged native diagnostic.
     @param diagnostic The owned native failure.
    */
    void report(diagnostic_type const& diagnostic) const noexcept { base_.report(diagnostic); }
};

/** Replaces a format's value context without changing its conversion options.
 @tparam Format The concrete CBOR format.
 @tparam Context The replacement concrete context.
 @param format The format to adapt by value.
 @param context The explicit storage/mapping context.
 @return A transparent context adapter supporting either diagnostic-wrapper order.
*/
template <configured_format Format, class Context>
auto with_context(Format format, Context context) {
    return context_adapter<Format, Context>(std::move(format), std::move(context));
}
}  // namespace webcpp::data_formats::cbor::adapters
#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_CONTEXT_HPP
