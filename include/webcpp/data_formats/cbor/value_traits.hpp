// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VALUE_TRAITS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VALUE_TRAITS_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <concepts>
#include <webcpp/data_formats/cbor/diagnostic.hpp>

namespace webcpp::data_formats::cbor {
/** Exact value adaptation customization point, specialized for supported directions only.

 A writer provides write(Encoder&, T const&, Context const&) returning the encoder's
 basic_result<void,traits_type>. It writes one complete root, leaving finish to the bridge.
 A reader provides read(Reader&, Context const&) returning basic_result<T,traits_type>.
 It consumes document_begin and one complete value; consuming document_end is optional.
 Repeated counting/writing calls must observe stable input and equivalent context policy.
 @tparam T The adapted application or DOM value type.
*/
template <class T>
struct value_traits;

/** A value specialization that writes to the selected concrete event encoder and context.
 @tparam T The adapted value type.
 @tparam Encoder The concrete bounded CBOR encoder.
 @tparam Context The concrete storage/mapping context.
*/
template <class T, class Encoder, class Context>
concept value_writable = requires(Encoder& encoder, T const& value, Context const& context) {
    {
        value_traits<T>::write(encoder, value, context)
    } -> std::same_as<basic_result<void, typename Encoder::traits_type>>;
};

/** A value specialization that consumes the pull-event reader with matching diagnostics.
 @tparam T The adapted value type.
 @tparam Reader The concrete pull-event reader.
 @tparam Context The concrete storage/mapping context.
*/
template <class T, class Reader, class Context>
concept value_readable = requires(Reader& reader, Context const& context) {
    {
        value_traits<T>::read(reader, context)
    } -> std::same_as<basic_result<T, typename Reader::traits_type>>;
};
}  // namespace webcpp::data_formats::cbor
#endif  // WEBCPP_DATA_FORMATS_CBOR_VALUE_TRAITS_HPP
