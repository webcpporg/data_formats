// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: the pull serializer refuses at compile time a source holding a sequence of unknown size.
#include <webcpp/data_formats/message_pack/adapters.hpp>

#include <boost/describe.hpp>

#include <forward_list>

struct unsized {
    std::forward_list<int> values;
};
BOOST_DESCRIBE_STRUCT(unsized, (), (values))

int main() {
    unsized const source{};
    webcpp::data_formats::message_pack::serializer writer;
    writer.reset(&source);
    return writer.done() ? 0 : 1;
}
