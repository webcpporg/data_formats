// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DIAGNOSTIC_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DIAGNOSTIC_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/error.hpp>
#include <webcpp/data_formats/cbor/types.hpp>

#include <boost/system/result.hpp>
#include <boost/system/system_error.hpp>
#include <boost/throw_exception.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <optional>
#include <string_view>

namespace webcpp::data_formats::cbor {

/** The layer that discovered a failure. */
enum class error_stage {
    /** Malformed wire structure. */ syntax,
    /** Invalid UTF-8. */ text,
    /** Unsupported or inexact destination conversion. */ conversion,
    /** An explicitly selected semantic or profile check. */ validation,
    /** An exceeded input or storage limit. */ resource,
    /** Output sink or encoder-state failure. */ output,
};

/** The meaning of one positional path component. */
enum class path_kind {
    /** An array element position. */ array_element,
    /** A map entry's key. */ map_key,
    /** A map entry's value. */ map_value,
    /** An encoded string chunk. */ string_chunk,
    /** A root inside an embedded CBOR payload. */ embedded_item,
};

/** A location component independent of input lifetime. */
struct path_component {
    /** The positional relationship to the parent. */
    path_kind kind{};
    /** Zero-based element, pair, chunk or embedded-root index. */
    std::uint64_t index{};
};

/** An allocation-free owned failure description.
 @tparam Traits The fixed diagnostic capacity policy.
*/
template <class Traits>
struct basic_diagnostic {
    /** Native CBOR or preserved external failure code. */
    boost::system::error_code code{};
    /** The layer that produced the failure. */
    error_stage stage{};
    /** Physical zero-based input byte offset when known. */
    std::optional<std::size_t> offset{};
    /** Initial physical byte of the affected tagged item when known. */
    std::optional<std::size_t> item_offset{};
    /** Root-most owned positional path. */
    std::array<path_component, Traits::diagnostic_path_capacity> path{};
    /** Number of initialized path components. */
    std::size_t path_size{};
    /** Whether a suffix could not be retained or reconstructed. */
    bool path_truncated{};

    /** Appends a path component while preserving the root-most prefix.
     @param component The next component from root toward the failure.
    */
    void append(path_component component) noexcept {
        if (path_size < path.size()) {
            path[path_size++] = component;
        } else {
            path_truncated = true;
        }
    }
};

/** The default fixed-capacity diagnostic. */
using diagnostic = basic_diagnostic<default_traits>;

/** A value or an owned diagnostic with the same traits policy.
 @tparam T The success value type, including void.
 @tparam Traits The diagnostic storage policy.
*/
template <class T, class Traits = default_traits>
using basic_result = boost::system::result<T, basic_diagnostic<Traits>>;

/** A default-traits value or failure.
 @tparam T The success value type, including void.
*/
template <class T>
using result = basic_result<T>;

/** Handles misuse of a failed result's throwing accessor.
 @tparam Traits The diagnostic storage policy.
 @param error The failed result's owned diagnostic.
 @param location The source location reported by Boost.System.
 @par Exceptions
 Throws boost::system::system_error when exceptions are enabled; otherwise terminates.
*/
template <class Traits>
[[noreturn]] inline void throw_exception_from_error(basic_diagnostic<Traits> const& error,
                                                    boost::source_location const& location) {
#ifdef WEBCPP_DATA_FORMATS_CBOR_NO_EXCEPTIONS
    static_cast<void>(error);
    static_cast<void>(location);
    std::terminate();
#else
    boost::throw_exception(boost::system::system_error(error.code), location);
#endif
}

namespace detail {

/** Constructs a located native failure without allocating. */
template <class Traits>
inline basic_diagnostic<Traits> failure(errc code, error_stage stage = error_stage::syntax,
                                        std::optional<std::size_t> offset = {},
                                        std::optional<std::size_t> item = {}) noexcept {
    basic_diagnostic<Traits> result{};
    result.code = make_error_code(code);
    result.stage = stage;
    result.offset = offset;
    result.item_offset = item;
    return result;
}

/** Counts or writes a diagnostic using bounded local numeric scratch. */
class diagnostic_writer {
    /** Empty during the counting pass. */
    std::span<char> output_{};
    /** Number of characters observed. */
    std::size_t size_{};

public:
    /** Binds the optional output span. */
    explicit diagnostic_writer(std::span<char> output = {}) noexcept : output_(output) {}

    /** Appends an already bounded spelling. */
    void append(std::string_view text) noexcept {
        if (!output_.empty()) {
            std::ranges::copy(text, output_.begin() + static_cast<std::ptrdiff_t>(size_));
        }
        size_ += text.size();
    }

    /** Appends an unsigned decimal number. */
    void number(std::uint64_t value) noexcept {
        std::array<char, 20> buffer{};
        const auto converted = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        append({buffer.data(), static_cast<std::size_t>(converted.ptr - buffer.data())});
    }

    /** Returns the counted or emitted size. */
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
};

/** Writes common location fields without formatting an allocating external error message. */
template <class Traits>
inline void write_diagnostic(diagnostic_writer& writer, basic_diagnostic<Traits> const& error) {
    writer.append(error.code.category().name());
    writer.append(":");
    if (error.code.category() == error_category()) {
        writer.append(error_name(error.code.value()));
    } else {
        const auto value = static_cast<std::int64_t>(error.code.value());
        if (value < 0) {
            writer.append("-");
        }
        writer.number(static_cast<std::uint64_t>(value < 0 ? -value : value));
    }
    if (error.offset) {
        writer.append(" offset=");
        writer.number(*error.offset);
    }
    if (error.item_offset) {
        writer.append(" item=");
        writer.number(*error.item_offset);
    }
    writer.append(" path=$");
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    const auto count = (std::min)(error.path_size, error.path.size());
    for (std::size_t i = 0; i < count; ++i) {
        switch (error.path[i].kind) {
            case path_kind::array_element: break;
            case path_kind::map_key: writer.append(".key"); break;
            case path_kind::map_value: writer.append(".value"); break;
            case path_kind::string_chunk: writer.append(".chunk"); break;
            case path_kind::embedded_item: writer.append(".embedded"); break;
        }
        writer.append("[");
        writer.number(error.path[i].index);
        writer.append("]");
    }
    if (error.path_truncated || error.path_size > count) {
        writer.append("...");
    }
}

}  // namespace detail

/** Formats a diagnostic transactionally into caller storage without a trailing zero.
 @tparam Traits The diagnostic capacity policy.
 @param error The diagnostic to format.
 @param output Caller-owned character storage.
 @return Written character count, or output_too_small with unchanged output.
*/
template <class Traits>
[[nodiscard]] inline basic_result<std::size_t, Traits> format_diagnostic(
    basic_diagnostic<Traits> const& error, std::span<char> output) {
    detail::diagnostic_writer count;
    detail::write_diagnostic(count, error);
    if (count.size() > output.size()) {
        return detail::failure<Traits>(errc::output_too_small, error_stage::output);
    }
    detail::diagnostic_writer writer(output);
    detail::write_diagnostic(writer, error);
    return writer.size();
}

}  // namespace webcpp::data_formats::cbor

#endif  // WEBCPP_DATA_FORMATS_CBOR_DIAGNOSTIC_HPP
