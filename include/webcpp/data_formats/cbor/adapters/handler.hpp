// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_HANDLER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_HANDLER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/event_receiver.hpp>

namespace webcpp::data_formats::cbor::adapters {

/** Adapts one concrete event consumer to every required parser callback.
 @tparam Consumer Callable accepting a const event descriptor and returning a traits-matched result.
 @tparam Traits Fixed storage and diagnostic capacities.
*/
template <class Consumer, class Traits = default_traits>
class event_handler : public detail::event_receiver<Consumer, Traits> {
public:
    /** Owns a concrete consumer without virtual dispatch or std::function.
     @param consumer The callback object, which may explicitly borrow caller state.
    */
    explicit event_handler(Consumer consumer)
        : detail::event_receiver<Consumer, Traits>(std::move(consumer)) {}
};

}  // namespace webcpp::data_formats::cbor::adapters

#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_HANDLER_HPP
