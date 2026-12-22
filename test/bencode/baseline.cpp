// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Compile the seven examples together to catch name collisions after the
// migration to Codecs. Each program also runs against its own transcript.
//
// Each program's main becomes an ordinary function whose original body is a
// nested block, followed here by an explicit return: the programs stay
// untouched and no function falls off its end.

#include <webcpp/data_formats/bencode.hpp>
#include <webcpp/data_formats/bencode/codecs.hpp>

#include <boost/container/vector.hpp>
#include <boost/describe.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/ordered_index.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include <boost/multi_index_container.hpp>
#include <boost/system/error_code.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming): renames the example's main
#define main(...) baseline_inspect(__VA_ARGS__) {
// NOLINTNEXTLINE(bugprone-suspicious-include): the example program itself is under test
#include "../../example/bencode/inspect.cpp"
return 0;
}
#undef main

// NOLINTNEXTLINE(readability-identifier-naming): renames the example's main
#define main(...) baseline_torrent(__VA_ARGS__) {
// NOLINTNEXTLINE(bugprone-suspicious-include): the example program itself is under test
#include "../../example/bencode/torrent.cpp"
return 0;
}
#undef main

// NOLINTNEXTLINE(readability-identifier-naming): renames the example's main
#define main(...) baseline_dht(__VA_ARGS__) {
// NOLINTNEXTLINE(bugprone-suspicious-include): the example program itself is under test
#include "../../example/bencode/dht.cpp"
return 0;
}
#undef main

// NOLINTNEXTLINE(readability-identifier-naming): renames the example's main
#define main(...) baseline_events(__VA_ARGS__) {
// NOLINTNEXTLINE(bugprone-suspicious-include): the example program itself is under test
#include "../../example/bencode/events.cpp"
return 0;
}
#undef main

// NOLINTNEXTLINE(readability-identifier-naming): renames the example's main
#define main(...) baseline_records(__VA_ARGS__) {
// NOLINTNEXTLINE(bugprone-suspicious-include): the example program itself is under test
#include "../../example/bencode/records.cpp"
return 0;
}
#undef main

// NOLINTNEXTLINE(readability-identifier-naming): renames the example's main
#define main(...) baseline_mapping(__VA_ARGS__) {
// NOLINTNEXTLINE(bugprone-suspicious-include): the example program itself is under test
#include "../../example/bencode/mapping.cpp"
return 0;
}
#undef main

// NOLINTNEXTLINE(readability-identifier-naming): renames the example's main
#define main(...) baseline_codecs(__VA_ARGS__) {
// NOLINTNEXTLINE(bugprone-suspicious-include): the example program itself is under test
#include "../../example/bencode/codecs.cpp"
return 0;
}
#undef main
