// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/cbor/adapters/wire.hpp>
#include <webcpp/data_formats/cbor/adapters/wire/codecs.hpp>
#include <webcpp/data_formats/cbor/view.hpp>
#include <webcpp/data_formats/cbor/views/index.hpp>

#include <boost/system/error_code.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

int main() {
    namespace cbor = webcpp::data_formats::cbor;
    namespace codecs = webcpp::codecs;

    // Retain one destination for successive sensor readings.
    std::array<std::byte, 256> buffer{};
    std::pmr::monotonic_buffer_resource pool(buffer.data(), buffer.size());
    std::pmr::vector<int> readings(&pool);
    readings.reserve(8);
    readings.assign({10, 12, 15});
    auto const* const storage = readings.data();
    auto const capacity = readings.capacity();
    auto const publish = [&](std::string_view source) {
        if (readings.get_allocator().resource() != &pool || readings.data() != storage ||
            readings.capacity() != capacity) {
            return false;
        }
        std::cout << source;
        for (int const value : readings) {
            std::cout << ' ' << value;
        }
        std::cout << '\n';
        return true;
    };

    // The first copy of [6, 25] ends halfway through the second integer.
    constexpr std::array<std::uint8_t, 4> packet{0x82, 6, 0x18, 25};
    auto const cut = std::span(packet).first<3>();
    auto const failed = codecs::decode_into(cbor::format(), cut, readings);
    if (failed || failed.error() != cbor::errc::unexpected_eof) {
        return 1;
    }
    std::cout << "Incomplete packet discarded\n";

    // The failed conversion may have changed the vector. Publish only a successful retry.
    if (!codecs::decode_into(cbor::format(), packet, readings) || !publish("Recovered")) {
        return 1;
    }

    // Validate one complete archive, then index its two rows in caller storage.
    constexpr std::array<std::uint8_t, 7> archive{0x82, 0x82, 10, 20, 0x81, 0x18, 30};
    auto const checked = cbor::views::read_item(archive);
    if (!checked) {
        return 1;
    }
    auto const table = checked->as_array();
    if (!table) {
        return 1;
    }
    std::array<cbor::views::index_record, 2> records{};
    cbor::views::index_workspace workspace(records);
    auto const rows = table->indexed(workspace);
    if (!rows || rows->size() != 2) {
        return 1;
    }

    // Consult the newest row first. The saved position still points to the first row.
    auto const first = rows->begin();
    auto const latest = std::ranges::next(first);
    boost::system::error_code ec;
    cbor::adapters::project(*latest, readings, ec);
    if (ec || !publish("Latest")) {
        return 1;
    }
    cbor::adapters::project(*first, readings, ec);
    if (ec || !publish("Earlier")) {
        return 1;
    }
    std::cout << "Same resource, capacity and storage\n";
}

// end::program[]
