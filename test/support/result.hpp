// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_TEST_SUPPORT_RESULT_HPP
#define WEBCPP_DATA_FORMATS_TEST_SUPPORT_RESULT_HPP

#include <webcpp/codecs.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace test_support {

/** Compare a Codecs byte result against a native byte fixture. */
inline std::vector<std::byte> octets(std::vector<std::uint8_t> const& data) {
    auto const bytes = std::as_bytes(std::span(data));
    return {bytes.begin(), bytes.end()};
}

/** Preserve the error for a separate assertion on the fixture. */
template <class Error>
std::vector<std::byte> take(webcpp::codecs::result<std::vector<std::uint8_t>> data, Error& ec) {
    ec = data.error();
    return data ? octets(*data) : std::vector<std::byte>{};
}

/** Extract a textual fixture while preserving the error for the test. */
template <class Error>
std::string take(webcpp::codecs::result<std::string> data, Error& ec) {
    ec = data.error();
    return data ? std::move(*data) : std::string{};
}

}  // namespace test_support

#endif  // WEBCPP_DATA_FORMATS_TEST_SUPPORT_RESULT_HPP
