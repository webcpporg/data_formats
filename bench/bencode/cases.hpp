// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_BENCH_CASES_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_BENCH_CASES_HPP

#include <cstddef>

namespace sample {

// Counters for the separate single-threaded allocation executable.
struct counts {
    std::size_t calls{}, peak{}, live{}, retained{};
    bool captured{};
};

void start_count();
void retain_count();
counts stop_count();

}  // namespace sample

#endif
