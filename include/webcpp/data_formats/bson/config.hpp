// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_CONFIG_HPP
#define WEBCPP_DATA_FORMATS_BSON_CONFIG_HPP

#include <webcpp/data_formats/config.hpp>

#ifdef __MRDOCS__
/** Suppress the throwing convenience operations of BSON. */
#define WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
#undef WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
#endif

#if defined(WEBCPP_DATA_FORMATS_NO_EXCEPTIONS) && !defined(WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS)
/** Suppress the throwing convenience operations of BSON. */
#define WEBCPP_DATA_FORMATS_BSON_NO_EXCEPTIONS
#endif

#endif  // WEBCPP_DATA_FORMATS_BSON_CONFIG_HPP
