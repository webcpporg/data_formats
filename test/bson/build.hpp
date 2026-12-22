// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// A byte builder for test fixtures, independent of the library's encoder:
// every length is computed here from the BSON 1.1 grammar.

#ifndef WEBCPP_DATA_FORMATS_BSON_TEST_BUILD_HPP
#define WEBCPP_DATA_FORMATS_BSON_TEST_BUILD_HPP

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace webcpp::test {

/** Owned fixture bytes. */
using bytes = std::vector<std::byte>;

/** Concatenate parts. */
inline bytes cat(std::initializer_list<bytes> parts) {
    bytes out;
    for (auto const& p : parts) {
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}

/** Little-endian bytes of an unsigned value of n bytes. */
inline bytes le(std::uint64_t v, std::size_t n) {
    bytes out;
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xffU));
    }
    return out;
}

/** An int32 field. */
inline bytes i32(std::int64_t v) {
    return le(static_cast<std::uint64_t>(v), 4);
}

/** Raw characters. */
inline bytes raw(std::string_view s) {
    bytes out;
    for (char c : s) {
        out.push_back(static_cast<std::byte>(c));
    }
    return out;
}

/** One byte. */
inline bytes byte1(unsigned v) {
    return {static_cast<std::byte>(v)};
}

/** A cstring: the characters and 0x00. */
inline bytes cstr(std::string_view s) {
    return cat({raw(s), byte1(0)});
}

/** A string: int32 length (content + 1), content, 0x00. */
inline bytes str(std::string_view s) {
    return cat({i32(static_cast<std::int64_t>(s.size()) + 1), raw(s), byte1(0)});
}

/** An element: type byte, key cstring, payload. */
inline bytes elem(unsigned type, std::string_view key, bytes const& payload) {
    return cat({byte1(type), cstr(key), payload});
}

/** A document: int32 total length, elements, 0x00. */
inline bytes doc(std::initializer_list<bytes> elements) {
    bytes body;
    for (auto const& e : elements) {
        body.insert(body.end(), e.begin(), e.end());
    }
    return cat({i32(static_cast<std::int64_t>(body.size()) + 5), body, byte1(0)});
}

/** A code with scope payload: int32 total, string, document. */
inline bytes code_with_scope(std::string_view code, bytes const& scope) {
    auto const s = str(code);
    auto const total =
        4 + static_cast<std::int64_t>(s.size()) + static_cast<std::int64_t>(scope.size());
    return cat({i32(total), s, scope});
}

/** A binary payload: int32 length, subtype, data. */
inline bytes binary(unsigned subtype, bytes const& data) {
    return cat({i32(static_cast<std::int64_t>(data.size())), byte1(subtype), data});
}

}  // namespace webcpp::test

#endif  // WEBCPP_DATA_FORMATS_BSON_TEST_BUILD_HPP
