// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// tag::program[]
#include <webcpp/data_formats/csv.hpp>

#include <boost/describe.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

// Print the callbacks; a piece expires when its callback returns.
struct printer {
    static bool on_table_begin(boost::system::error_code& /*ec*/) { return true; }

    static bool on_table_end(std::uint64_t records, boost::system::error_code& /*ec*/) {
        std::cout << "end of table, " << records << " records\n";
        return true;
    }

    static bool on_row_begin(std::uint64_t row, boost::system::error_code& /*ec*/) {
        std::cout << "row " << row << ':';
        return true;
    }

    static bool on_row_end(std::uint64_t /*row*/, std::uint64_t fields,
                           boost::system::error_code& /*ec*/) {
        std::cout << " (" << fields << " fields)\n";
        return true;
    }

    static bool on_field_part(std::string_view piece, std::uint64_t /*size*/,
                              boost::system::error_code& /*ec*/) {
        std::cout << " [" << piece << "...";
        return true;
    }

    static bool on_field(std::string_view piece, std::uint64_t size,
                         boost::system::error_code& /*ec*/) {
        std::cout << " [" << piece << "] " << size << 'B';
        return true;
    }
};

struct file_entry {
    std::string name;
    std::uint64_t length{};
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, length))

}  // namespace

int main() {
    namespace csv = webcpp::data_formats::csv;
    std::string_view const table = "name,length\r\n\"c\"\"d\",42\r\n";
    // Chunks end between the doubled quotes, inside the number and between CR and LF.
    std::vector<std::string_view> const chunks{
        table.substr(0, 16),
        table.substr(16, 5),
        table.substr(21, 2),
        table.substr(23),
    };

    csv::parse_options const rfc4180;
    csv::basic_parser<printer> events(rfc4180);
    boost::system::error_code ec;
    for (std::size_t i = 0; i < chunks.size() && !ec; ++i) {
        events.write_some(i + 1 < chunks.size(), chunks[i], ec);
    }

    // The same chunks fill records directly; a number converts only when complete.
    std::vector<file_entry> files;
    csv::read_options const options;
    csv::parser_for<std::vector<file_entry>> typed(options.parsing, &files, options);
    for (std::size_t i = 0; i < chunks.size() && !ec; ++i) {
        typed.write_some(i + 1 < chunks.size(), chunks[i], ec);
    }
    if (ec || !typed.done()) {
        return 1;
    }
    std::cout << files[0].name << " has " << files[0].length << " bytes\n";
}

// end::program[]
