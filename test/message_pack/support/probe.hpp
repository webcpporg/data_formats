// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// An application type that reaches every leaf and container of the typed
// mapping, for the mapping fuzz target and its deterministic replay.

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_PROBE_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_PROBE_HPP

#include "model.hpp"

#include <webcpp/data_formats/message_pack/timestamp.hpp>

#include <boost/describe.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace model {

/** Every leaf kind, a nested record, sequences and both key kinds. */
struct probe {
    std::vector<file_entry> files;
    std::map<std::string, std::string> tags;
    std::map<std::int64_t, std::vector<std::byte>> blobs;
    std::vector<double> numbers;
    float ratio{};
    bool flag{};
    webcpp::data_formats::message_pack::timestamp at;
    std::int8_t tiny{};

    /** Floats compare by bits, so NaN payloads and signed zeroes count. */
    bool operator==(probe const& o) const {
        if (numbers.size() != o.numbers.size()) {
            return false;
        }
        for (std::size_t i = 0; i < numbers.size(); ++i) {
            if (std::bit_cast<std::uint64_t>(numbers[i]) !=
                std::bit_cast<std::uint64_t>(o.numbers[i])) {
                return false;
            }
        }
        return files == o.files && tags == o.tags && blobs == o.blobs &&
               std::bit_cast<std::uint32_t>(ratio) == std::bit_cast<std::uint32_t>(o.ratio) &&
               flag == o.flag && at == o.at && tiny == o.tiny;
    }
};
BOOST_DESCRIBE_STRUCT(probe, (), (files, tags, blobs, numbers, ratio, flag, at, tiny))

}  // namespace model

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_PROBE_HPP
