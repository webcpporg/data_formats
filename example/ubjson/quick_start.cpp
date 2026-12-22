// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Describe a record once, write it as UBJSON and read it back.

// tag::program[]
#include <webcpp/data_formats/ubjson/codecs.hpp>

#include <webcpp/data_formats/ubjson.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <print>
#include <string>
#include <string_view>

namespace {

struct file_entry {
    std::string name;
    std::uint64_t size{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

}  // namespace

// Every format writes `size` under the key "length".
template <>
inline constexpr std::string_view webcpp::wire::field_name<&file_entry::size> = "length";

int main() {
    namespace ub = webcpp::data_formats::ubjson;
    boost::system::error_code ec;

    // tag::encode[]
    file_entry const entry{.name = "demo", .size = 42};
    auto const bytes_result =
        webcpp::codecs::encode(ub::format(), entry, webcpp::codecs::tokens::return_string);
    if (!bytes_result) {
        return 1;
    }
    auto const& bytes = *bytes_result;
    // end::encode[]
    if (ec) {
        return 1;
    }
    std::print("{} bytes:", bytes.size());
    for (unsigned char const c : bytes) {
        std::print(" {:02x}", c);
    }
    std::print("\n");

    // tag::decode_into[]
    file_entry back;
    ec = webcpp::codecs::decode_into(ub::format(), bytes, back).error();
    // end::decode_into[]
    if (ec) {
        return 1;
    }
    std::println("name {}, length {}", back.name, static_cast<unsigned long long>(back.size));

    // A closed record refuses a key it does not describe.
    ec = webcpp::codecs::decode_into(ub::format(),
                                     std::string_view("{U\x04nameS\x55\x01xU\x05owner"
                                                      "Z}"),
                                     back)
             .error();
    std::println("unknown key: {}", ec.message());
}

// end::program[]
