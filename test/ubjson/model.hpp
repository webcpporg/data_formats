// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The shared application schema of the Wire mission: a file entry whose
// `size` member is renamed `length` for every format with
// wire::field_name, and a manifest nesting a sequence of entries and a
// dynamic map of tags. Also helpers to read every input path of the
// mapping, so tests compare them with one call.

#ifndef WEBCPP_DATA_FORMATS_UBJSON_TEST_MODEL_HPP
#define WEBCPP_DATA_FORMATS_UBJSON_TEST_MODEL_HPP

#include <webcpp/data_formats/ubjson/codecs.hpp>

#include "support.hpp"

#include <webcpp/data_formats/ubjson.hpp>

#include <webcpp/wire/cursor.hpp>
#include <webcpp/wire/names.hpp>

#include <boost/describe.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace model {

struct file_entry {
    std::string name;
    std::uint64_t size{};
    bool operator==(file_entry const&) const = default;
};
BOOST_DESCRIBE_STRUCT(file_entry, (), (name, size))

struct manifest {
    std::vector<file_entry> files;
    std::unordered_map<std::string, std::string> tags;
    bool operator==(manifest const&) const = default;
};
BOOST_DESCRIBE_STRUCT(manifest, (), (files, tags))

}  // namespace model

template <>
inline constexpr std::string_view webcpp::wire::field_name<&model::file_entry::size> = "length";

namespace test {

/** Independent encodings of the shared entry and one-entry manifest. */
inline constexpr std::string_view entry_hex =
    "7b 23 55 02 55 04 6e 61 6d 65 53 55 04 64 65 6d 6f 55 06 6c 65 6e 67 74 68 55 2a";

inline std::string manifest_hex() {
    return "7b 23 55 02 55 05 66 69 6c 65 73 5b 23 55 01 " + std::string(entry_hex) +
           " 55 04 74 61 67 73 7b 23 55 01 55 01 6b 53 55 01 76";
}

/** The outcome of one typed read. */
// The analysis flags the special members of the Boost containers, which may allocate.
template <class T>
struct typed {  // NOLINT(bugprone-exception-escape)
    T value{};
    code error;
    /** Absolute offset of the error where the path reports one: the offending
        byte, the rejected value, or the first byte after the root. */
    std::size_t offset{};
};

/** decode_into over the whole input. */
template <class T>
typed<T> read_parse(ub::byte_view in, ub::parse_options const& o = {},
                    webcpp::wire::project_options p = {}) {
    typed<T> r;
    r.error = webcpp::codecs::decode_into(ub::format{.limits = o.limits, .mapping = p}, in, r.value)
                  .error();
    return r;
}

/** parser_for with the input split once at k, final at the end. */
template <class T>
typed<T> read_split(ub::byte_view in, std::size_t k, ub::parse_options const& o = {},
                    webcpp::wire::project_options p = {}) {
    typed<T> r;
    ub::parser_for<T> reader(o, &r.value, p);
    auto n = reader.write_some(true, in.first(k), r.error);
    if (!r.error && !reader.done()) {
        n += reader.write_some(false, in.subspan(n), r.error);
    }
    r.offset = reader.error_offset();
    if (!r.error) {
        auto const rest = in.subspan(n);
        auto const noops = ub::detail::leading_noops(rest);
        if (noops != rest.size()) {
            r.error = ub::errc::trailing_data;
            r.offset = n + noops;
        }
    }
    return r;
}

/** A cursor driving the typed reader through wire::drive. */
template <class T>
typed<T> read_cursor(ub::byte_view in, ub::parse_options const& o = {},
                     webcpp::wire::project_options p = {}) {
    typed<T> r;
    // Capture the native offset immediately on a priming failure.
    // wire::drive also checks the cursor's sticky error before visiting a value.
    ub::cursor c(in, r.error, o);
    if (r.error) {
        r.offset = c.error_offset();
        return r;
    }
    ub::adapters::typed_reader<T> reader(r.value, p);
    // The reader stops after its root's last event, which the pump consumes:
    // the single-root cursor then checks that only no-op bytes follow.
    webcpp::wire::drive(c, reader, r.error);
    if (!r.error && (!c.done() || !reader.done())) {
        r.error = ub::errc::incomplete;
    }
    // A grammar failure is the cursor's; a refusal leaves it on the rejected event.
    if (r.error) {
        r.offset = c.error() ? c.error_offset() : c.wire_event().offset;
    }
    return r;
}

/** parse_view then adapters::project. */
template <class T>
typed<T> read_view(ub::byte_view in, ub::parse_options const& o = {},
                   webcpp::wire::project_options p = {}) {
    typed<T> r;
    auto doc = ub::parse_view(in, o);
    if (!doc) {
        r.error = doc.error().code;
        return r;
    }
    ub::adapters::project(doc->root(), r.value, r.error, p);
    return r;
}

}  // namespace test

#endif  // WEBCPP_DATA_FORMATS_UBJSON_TEST_MODEL_HPP
