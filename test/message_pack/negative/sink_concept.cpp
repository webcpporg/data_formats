// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: an encoder needs a sink with write(byte_view, error_code&).
#include <webcpp/data_formats/message_pack/encoder.hpp>

#include <vector>

int main() {
    std::vector<int> not_a_sink;
    webcpp::data_formats::message_pack::encoder<std::vector<int>> e(not_a_sink);
    return e.done() ? 0 : 1;
}
