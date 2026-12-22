// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: A temporary document cannot lend its index to escaping rows.
#include <webcpp/data_formats/csv/views.hpp>

#include <utility>

void escape(webcpp::data_formats::csv::views::document_view&& document) {
    (void)std::move(document).rows();
}

int main() {
    return 0;
}
