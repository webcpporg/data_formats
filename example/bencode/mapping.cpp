// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <webcpp/data_formats/bencode/adapters.hpp>

#include <boost/describe.hpp>
#include <boost/system/error_code.hpp>

#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace be = webcpp::data_formats::bencode;
using namespace std::string_view_literals;

namespace {

struct bundle {
    std::string name;
    std::vector<std::string> paths;
};
BOOST_DESCRIBE_STRUCT(bundle, (), (name, paths))

struct manifest {
    bundle info;
    std::unordered_map<std::string, std::string> tags;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (info, tags))

}  // namespace

template <>
inline constexpr std::string_view be::adapters::field_name<&bundle::paths> = "file list"sv;

int main() {
    constexpr auto wire = "d4:infod9:file listl5:a.bine4:name4:demoe4:tagsd4:team2:qaee"sv;
    boost::system::error_code ec;
    manifest data;
    ec = webcpp::codecs::decode_into(be::format(), wire, data).error();
    if (ec || data.info.name != "demo" || data.info.paths.size() != 1 ||
        !data.tags.contains("team")) {
        return 1;
    }

    data.info.paths.emplace_back("b.bin");
    data.tags.emplace("env", "dev");
    auto const bytes_result =
        webcpp::codecs::encode(be::format(), data, webcpp::codecs::tokens::return_string);
    if (!bytes_result) {
        return 1;
    }
    auto const& bytes = *bytes_result;
    if (ec) {
        return 2;
    }
    std::cout << bytes << '\n';
}

// end::program[]
