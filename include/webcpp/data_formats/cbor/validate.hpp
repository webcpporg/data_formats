// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VALIDATE_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VALIDATE_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/view.hpp>

namespace webcpp::data_formats::cbor::views {

/** Validates one complete root and its framing without creating an owning value.
 @tparam Traits Fixed storage and diagnostic capacities.
 @param input Immutable encoded bytes.
 @param reads Per-operation resource limits.
 @param validation Additional selected checks.
 @return Success or the first owned diagnostic.
*/
template <class Traits = default_traits>
[[nodiscard]] inline basic_result<void, Traits> validate(bytes_view input,
                                                         read_options reads = read_options(),
                                                         validation_options validation = {}) {
    const auto checked = read_item<Traits>(input, reads, validation);
    if (!checked) {
        return checked.error();
    }
    return {};
}

}  // namespace webcpp::data_formats::cbor::views

#endif  // WEBCPP_DATA_FORMATS_CBOR_VALIDATE_HPP
