// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A temporary document cannot lend its index to an escaping child.
#include <webcpp/data_formats/bencode/views.hpp>

#include <utility>

void escape(webcpp::data_formats::bencode::views::document_view&& document) {
    (void)std::move(document).root();
}

int main() {
    return 0;
}
