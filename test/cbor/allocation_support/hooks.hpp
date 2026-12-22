// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#ifndef WEBCPP_DATA_FORMATS_CBOR_TEST_ALLOCATION_HOOKS_HPP
#define WEBCPP_DATA_FORMATS_CBOR_TEST_ALLOCATION_HOOKS_HPP
#include <cstddef>

namespace allocation_hooks {
/** Returns the process allocation count without changing it. */
std::size_t count() noexcept;
}  // namespace allocation_hooks
#endif
