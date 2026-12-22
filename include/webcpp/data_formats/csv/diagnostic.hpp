// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_DIAGNOSTIC_HPP
#define WEBCPP_DATA_FORMATS_CSV_DIAGNOSTIC_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>

#include <boost/assert/source_location.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>
#include <boost/system/system_error.hpp>

#include <cstdint>
#include <exception>

namespace webcpp::data_formats::csv {

/** A place in a table: an absolute byte offset with its record and field.

    Records count from zero and include the header record when the dialect
    declares one. RFC 7111 numbers the same records from one.
*/
struct position {
    /** Bytes before the position, counted from the first input byte. */
    std::uint64_t offset{};
    /** Zero-based record index. */
    std::uint64_t row{};
    /** Zero-based field index inside the record. */
    std::uint64_t field{};

    /** Compare every coordinate.
        @return True when the positions are identical.
    */
    friend constexpr bool operator==(position, position) = default;
};

/** A self-contained failure that retains neither the input nor any field. */
struct diagnostic {
    /** The reason, usually in the webcpp.csv category; a handler may supply its own. */
    boost::system::error_code code{};
    /** Where the reader detected the failure. */
    csv::position where{};
};

/** A value or a located diagnostic.
    @tparam T Success type, including void for a status-only operation.
*/
template <class T>
using result = boost::system::result<T, diagnostic>;

/** Handle access to the value of a failed result.

    Boost.System finds this overload by argument-dependent lookup when
    `result::value()` is called on a failure.
    @param d Stored diagnostic.
    @param loc Location of the invalid access.
    @note A build without exceptions terminates the program.
*/
[[noreturn]] inline void throw_exception_from_error(diagnostic const& d,
                                                    boost::source_location const& loc) {
#ifdef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
    static_cast<void>(d);
    static_cast<void>(loc);
    std::terminate();
#else
    boost::system::throw_exception_from_error(d.code, loc);
#endif
}

}  // namespace webcpp::data_formats::csv

#endif  // WEBCPP_DATA_FORMATS_CSV_DIAGNOSTIC_HPP
