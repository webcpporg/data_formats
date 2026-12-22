// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include <webcpp/data_formats/cbor/config.hpp>
#include "fuzz_support.hpp"

/** LibFuzzer entry; build separately with -fsanitize=fuzzer,address,undefined. */
// LibFuzzer requires this ABI spelling.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size) {
    corpus::check_input({data, size});
    return 0;
}
