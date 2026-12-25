// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_ADAPTERS_WRITER_HPP
#define WEBCPP_DATA_FORMATS_BSON_ADAPTERS_WRITER_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/adapters/binding.hpp>
#include <webcpp/data_formats/bson/encoder.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/options.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <webcpp/wire/bytes.hpp>
#include <webcpp/wire/output.hpp>

#include <boost/system/result.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webcpp::data_formats::bson::adapters {

namespace detail {

/** Present a BSON encoder as a Wire structural writer.

    Every Wire operation maps to one encoder operation: records and dynamic
    maps are documents, sequences are arrays whose keys the encoder
    generates, and each leaf is written with the type the binding gives it.
    Record keys keep their declaration order; map entries follow iteration,
    or unsigned byte order under map_order::bytewise. It serves the push
    encoder (any seekable sink) and the pull encoder of the serializer.
    @tparam Encoder bson::encoder<Sink> or bson::pull_encoder.
*/
template <class Encoder>
struct wire_writer {
    /** The result of every operation. */
    using status = boost::system::result<void>;

    /** Encoder borrowed for one step. */
    Encoder& out;
    /** Map order for an encoder without options of its own. */
    map_order maps = map_order::iteration;
    /** Refusal raised by the binding before it can call the encoder. */
    code conversion_error{};

    /** Open a record. */
    status begin_record(std::size_t /*unused*/) { return out.begin_document(); }

    /** Write a record key. */
    status field(std::string_view name) { return out.key(name); }

    /** Close a record. */
    status end_record() { return out.end_document(); }

    /** Open a sequence. */
    status begin_sequence(std::optional<std::size_t> /*unused*/) { return out.begin_array(); }

    /** Close a sequence. */
    status end_sequence() { return out.end_array(); }

    /** Open a dynamic map. */
    status begin_map(std::optional<std::size_t> /*unused*/) { return out.begin_document(); }

    /** Close a dynamic map. */
    status end_map() { return out.end_document(); }

    /** Write a dynamic key. */
    status map_key(std::string const& key) { return out.key(key); }

    /** Write one leaf with its BSON type. */
    template <class T>
    status leaf(T const& value) {
        if constexpr (std::same_as<T, bool>) {
            return out.boolean(value);
        } else if constexpr (integer_leaf<T>) {
            if constexpr (std::is_signed_v<T> && sizeof(T) <= 4) {
                return out.int32(static_cast<std::int32_t>(value));
            } else if constexpr (std::is_signed_v<T> || sizeof(T) <= 4) {
                return out.int64(static_cast<std::int64_t>(value));
            } else {
                // The parentheses keep a windows.h max macro from expanding.
                // NOLINTNEXTLINE(readability-redundant-parentheses)
                if (value > static_cast<T>((std::numeric_limits<std::int64_t>::max)())) {
                    conversion_error = make_error_code(errc::unsupported_value);
                    return conversion_error;
                }
                return out.int64(static_cast<std::int64_t>(value));
            }
        } else if constexpr (std::same_as<T, double>) {
            return out.float64(value);
        } else if constexpr (std::same_as<T, std::string>) {
            return out.string(value);
        } else if constexpr (std::same_as<T, std::vector<std::byte>>) {
            return out.binary(byte_view(value));
        } else if constexpr (std::same_as<T, bson::object_id>) {
            return out.object_id(value);
        } else if constexpr (std::same_as<T, bson::decimal128>) {
            return out.decimal128(value);
        } else if constexpr (std::same_as<T, bson::timestamp>) {
            return out.timestamp(value);
        } else {
            static_assert(std::same_as<T, bson::utc_datetime>);
            return out.datetime(value.milliseconds);
        }
    }

    /** Whether dynamic map keys are sorted.
        @return True under map_order::bytewise.
    */
    [[nodiscard]] bool sort_map_keys() const noexcept {
        if constexpr (requires { out.options().maps; }) {
            return out.options().maps == map_order::bytewise;
        } else {
            return maps == map_order::bytewise;
        }
    }

    /** Compare dynamic keys as unsigned bytes. */
    [[nodiscard]] static bool map_key_less(std::string const& a, std::string const& b) noexcept {
        return wire::compare_bytes(a, b) < 0;
    }
};

}  // namespace detail

/** Write one application value as a complete BSON document with the push encoder.

    The traversal submits one encoder operation per step and builds nothing
    in between. The encoder checks every operation; the first failure is
    returned and the root is incomplete. On success the encoder is done().
    @tparam Sink A seekable sink.
    @tparam T A described record or a dynamic map.
    @param out Encoder positioned before a root.
    @param value Source kept alive and unchanged during the call.
    @param maps Order of dynamic map entries.
    @return Success, or the first failure.
*/
template <class Sink, document_source T>
[[nodiscard]] boost::system::result<void> write(encoder<Sink>& out, T const& value,
                                                map_order maps = map_order::iteration) {
    detail::wire_writer<encoder<Sink>> writer{out, maps};
    if (!wire::write_direct<detail::wire_binding>(value, writer)) {
        return writer.conversion_error ? writer.conversion_error : out.error();
    }
    return {};
}

}  // namespace webcpp::data_formats::bson::adapters

#endif  // WEBCPP_DATA_FORMATS_BSON_ADAPTERS_WRITER_HPP
