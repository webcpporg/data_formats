// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_TEST_ODR_MODEL_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_TEST_ODR_MODEL_HPP

// A model written against the approved reference: an adapters::field_name
// specialization and an ADL bencode_cursor overload, shared by two
// translation units of one program, plus a shared Wire name.

#include <webcpp/data_formats/bencode/adapters.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace odr {
struct piece {
    std::string hash;
    std::uint32_t index{};
    bool operator==(piece const&) const = default;
};
BOOST_DESCRIBE_STRUCT(piece, (), (hash, index))

// Written by the application's own traversal, found by argument-dependent lookup.
struct counter {
    int value{};
};

inline auto bencode_cursor(counter const& c) {
    return [n = c.value](auto& writer) { return writer.integer(n); };
}

/** What one translation unit observed. */
struct report {
    std::string pieces;
    std::string counter;
    std::vector<piece> parsed;
    std::vector<piece> read;
    std::string_view const* override_address{};
    void const* layout_address{};
};

report first_unit();
report second_unit();
}  // namespace odr

template <>
inline constexpr std::string_view
    webcpp::data_formats::bencode::adapters::field_name<&odr::piece::hash> = "piece hash";
template <>
inline constexpr std::string_view webcpp::wire::field_name<&odr::piece::index> = "i";

#endif
