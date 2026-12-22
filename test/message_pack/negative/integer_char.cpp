// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a character is text, not a number; it needs an explicit conversion.
#include <webcpp/data_formats/message_pack/encoder.hpp>

int main() {
    webcpp::data_formats::message_pack::count_sink sink;
    webcpp::data_formats::message_pack::encoder<webcpp::data_formats::message_pack::count_sink> e(
        sink);
    return e.integer('a') ? 0 : 1;
}
