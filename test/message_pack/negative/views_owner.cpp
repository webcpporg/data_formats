// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: a temporary document cannot lend its index to an escaping handle.
#include <webcpp/data_formats/message_pack/views.hpp>

#include <utility>

void escape(webcpp::data_formats::message_pack::views::document_view&& document) {
    (void)std::move(document).root();
}

int main() {
    return 0;
}
