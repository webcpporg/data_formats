// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats/bencode/types.hpp>

// reason: a token index does not locate a source byte.
webcpp::data_formats::bencode::byte_offset offset = webcpp::data_formats::bencode::token_index{7};
