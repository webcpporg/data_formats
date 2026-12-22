// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <webcpp/data_formats.hpp>

#ifndef WEBCPP_CONFIG_HPP
#error "Data Formats must import the global configuration"
#endif

#if defined(WEBCPP_TEST_DATA_FORMATS_ALL_OFF) || defined(WEBCPP_TEST_DATA_FORMATS_DEVELOPER_DEFINED)
#ifndef WEBCPP_DATA_FORMATS_NO_EXCEPTIONS
#error "The family must preserve a global or local exception opt-out"
#endif
#elif defined(WEBCPP_HAS_EXCEPTIONS) == defined(WEBCPP_DATA_FORMATS_NO_EXCEPTIONS)
#error "The family must follow the global exception configuration"
#endif

#if defined(WEBCPP_DATA_FORMATS_CSV_CONFIG_HPP) || defined(WEBCPP_DATA_FORMATS_CBOR_CONFIG_HPP) || \
    defined(WEBCPP_DATA_FORMATS_BSON_CONFIG_HPP) ||                                                \
    defined(WEBCPP_DATA_FORMATS_BENCODE_CONFIG_HPP) ||                                             \
    defined(WEBCPP_DATA_FORMATS_MESSAGE_PACK_CONFIG_HPP) ||                                        \
    defined(WEBCPP_DATA_FORMATS_UBJSON_CONFIG_HPP)
#error "The family entry header must leave all component headers unused"
#endif

int main() {
    return 0;
}
