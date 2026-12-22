// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_DOCUMENT_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_DOCUMENT_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <optional>
#include <type_traits>
#include <webcpp/data_formats/cbor/adapters/context.hpp>
#include <webcpp/data_formats/cbor/adapters/detail/document_date.hpp>
#include <webcpp/data_formats/cbor/adapters/detail/document_number.hpp>
#include <webcpp/data_formats/cbor/codecs.hpp>
#include <webcpp/document/containers.hpp>
#include <webcpp/document/document.hpp>
#include <webcpp/document/literal.hpp>
#include <webcpp/document/value.hpp>

namespace webcpp::data_formats::cbor::adapters {
/** Explicit date semantics for document values. */
enum class date_mapping {
    /** Dates and date tags are unsupported. */ disabled,
    /** Tag 0, UTC, four-digit years and exact milliseconds. */ utc_rfc3339,
    /** Tag 1 with native integer or exactly representable binary seconds. */
    epoch_seconds_exact,
};
/** Numeric wire representation, independent of document's normalized numeric
 * storage. */
enum class document_number_mapping {
    /** Use native integer encoding whenever it preserves the numeric value. */
    prefer_integer,
    /** Encode finite decimal values as tag 4, including integral decimals. */
    decimal_fraction,
};
/** One borrowed key/value record in deterministic map-order workspace.
 @tparam Traits Document representation policy.
 @tparam Storage Document image ownership policy.
*/
template <class Traits, class Storage>
using document_order_entry =
    decltype(std::declval<webcpp::document::basic_const_value<Traits, Storage>>()
                 .entries()
                 .begin())::value_type;

/** Explicit document storage, exact mapping policies and temporary workspace.
 @tparam Traits Document representation policy.
 @tparam Storage Owned or external image policy.
 @note All spans are borrowed and must remain valid for the operation. The
 external image must also outlive the returned document. Scratch and backing
 spans must not overlap each other or input/output storage. No scratch arena
 silently falls back to an allocator.
*/
template <class Traits = webcpp::document::default_traits, class Storage = webcpp::document::owned>
struct document_context {
    /** Maximum owned image capacity in bytes. */ std::uint64_t max_bytes =
        webcpp::document::default_max_bytes;
    /** Aligned external image storage; unused for owned construction. */ std::span<std::byte>
        backing{};
    /** Joining space for a fragmented string, key, bytes value or date text. */
    std::span<std::uint8_t> string_workspace{};
    /** Base-10 coefficient digits for bignums requiring more than the inline 64
     * digits. */
    std::span<std::uint8_t> number_workspace{};
    /** Records for the sum of entry counts of simultaneously open deterministic
     * maps. */
    std::span<document_order_entry<Traits, Storage>> map_order{};
    /** Dates are unsupported unless a mapping is selected. */ date_mapping dates =
        date_mapping::disabled;
    /** Preferred wire form of finite decimal values. */
    document_number_mapping numbers = document_number_mapping::prefer_integer;
};
}  // namespace webcpp::data_formats::cbor::adapters

namespace webcpp::data_formats::cbor::detail {
/** Copies matching context settings, or selects the documented owned defaults.
 */
template <class Traits, class Storage, class Context>
adapters::document_context<Traits, Storage> document_settings(Context const& context) {
    if constexpr (std::same_as<Context, adapters::document_context<Traits, Storage>>) {
        return context;
    } else {
        return {};
    }
}

/** Maps public document failures without exposing private implementation types.
 */
inline errc document_error(boost::system::error_code const& error) {
    if (error == webcpp::document::errc::capacity) {
        return errc::output_too_small;
    }
    if (error == webcpp::document::errc::range) {
        return errc::number_out_of_range;
    }
    return errc::unsupported_representation;
}

/** Fetches one required pull event, retaining parser diagnostics. */
template <class Reader>
basic_result<basic_event_view<typename Reader::traits_type>, typename Reader::traits_type>
document_next(Reader& reader) {
    auto next = reader.next();
    if (!next) {
        return next.error();
    }
    if (!*next) {
        return reader.failure(errc::unexpected_eof);
    }
    return **next;
}

/** Joins only physically fragmented payloads, borrowing contiguous
 * complete-buffer bytes. */
template <class Reader>
basic_result<bytes_view, typename Reader::traits_type> document_blob(
    Reader& reader, event_kind opening, std::span<std::uint8_t> scratch) {
    const bool text = opening == event_kind::begin_text;
    bytes_view data{};
    bool copied = false;
    for (;;) {
        auto event = document_next(reader);
        if (!event) {
            return event.error();
        }
        if (event->type() == (text ? event_kind::end_text : event_kind::end_bytes)) {
            return data;
        }
        bytes_view part{};
        if (event->type() == event_kind::text_part) {
            const auto string = *event->as_text_part();
            part = {reinterpret_cast<std::uint8_t const*>(string.data()), string.size()};
        } else if (event->type() == event_kind::bytes_part) {
            part = *event->as_bytes_part();
        } else {
            continue;
        }
        if (part.empty()) {
            continue;
        }
        if (data.empty() && !copied) {
            data = part;
            continue;
        }
        if (!copied && data.data() + data.size() == part.data()) {
            data = bytes_view(data.data(), data.size() + part.size());
            continue;
        }
        if (data.size() > scratch.size() || part.size() > scratch.size() - data.size()) {
            return reader.failure(errc::workspace_too_small, error_stage::resource);
        }
        if (!copied) {
            std::memcpy(scratch.data(), data.data(), data.size());
            copied = true;
        }
        std::memcpy(scratch.data() + data.size(), part.data(), part.size());
        data = bytes_view(scratch.data(), data.size() + part.size());
    }
}

/** Reads a native or bignum integer coefficient, preserving arbitrary
 * leading/trailing zeros. */
template <class Reader>
basic_result<bool, typename Reader::traits_type> document_mantissa(
    Reader& reader, basic_event_view<typename Reader::traits_type> const& first,
    document_coefficient& coefficient) {
    if (first.type() == event_kind::unsigned_integer ||
        first.type() == event_kind::negative_integer) {
        const bool negative = first.type() == event_kind::negative_integer;
        if (!coefficient.assign(*first.as_uint64()) ||
            (negative && !coefficient.multiply_add(1, 1))) {
            return reader.failure(errc::workspace_too_small, error_stage::resource);
        }
        return negative;
    }
    if (first.type() != event_kind::tag || (*first.as_uint64() != 2 && *first.as_uint64() != 3)) {
        return reader.failure(errc::invalid_tag_content);
    }
    const bool negative = *first.as_uint64() == 3;
    auto opening = document_next(reader);
    if (!opening) {
        return opening.error();
    }
    if (opening->type() != event_kind::begin_bytes) {
        return reader.failure(errc::invalid_tag_content);
    }
    coefficient.size = 0;
    for (;;) {
        auto next = document_next(reader);
        if (!next) {
            return next.error();
        }
        if (next->type() == event_kind::end_bytes) {
            break;
        }
        if (next->type() != event_kind::bytes_part) {
            continue;
        }
        for (auto const byte : *next->as_bytes_part()) {
            if (!coefficient.multiply_add(256, byte)) {
                return reader.failure(errc::workspace_too_small, error_stage::resource);
            }
        }
    }
    if (negative && !coefficient.multiply_add(1, 1)) {
        return reader.failure(errc::workspace_too_small, error_stage::resource);
    }
    return negative;
}

/** Converts one IEEE value to the exact configured document number
 * representation. */
template <class Number, class Reader>
basic_result<Number, typename Reader::traits_type> read_document_float(
    Reader& reader, basic_event_view<typename Reader::traits_type> const& first) {
    const auto bits = *first.as_float_bits();
    if constexpr (std::same_as<Number, double>) {
        return as_double(bits);
    } else {
        const auto digits = exact_binary_digits(bits);
        if (!digits) {
            return reader.failure(errc::number_out_of_range);
        }
        const auto value = exact_document_number<Number>(*digits);
        if (!value) {
            return reader.failure(errc::number_out_of_range);
        }
        return *value;
    }
}

/** Reads a two-element decimal-fraction prefix and selects its mantissa event.
 */
template <class Reader>
basic_result<std::int64_t, typename Reader::traits_type> read_document_exponent(
    Reader& reader, basic_event_view<typename Reader::traits_type>& first) {
    auto opening = document_next(reader);
    if (!opening) {
        return opening.error();
    }
    if (opening->type() != event_kind::begin_array ||
        (*opening->as_count() && **opening->as_count() != 2)) {
        return reader.failure(errc::invalid_tag_content);
    }
    auto power = document_next(reader);
    if (!power) {
        return power.error();
    }
    if (power->type() != event_kind::unsigned_integer &&
        power->type() != event_kind::negative_integer) {
        return reader.failure(errc::invalid_tag_content);
    }
    const auto argument = *power->as_uint64();
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    if (argument > static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
        return reader.failure(errc::number_out_of_range);
    }
    const auto exponent = power->type() == event_kind::negative_integer
                              ? -static_cast<std::int64_t>(argument) - 1
                              : static_cast<std::int64_t>(argument);
    auto mantissa = document_next(reader);
    if (!mantissa) {
        return mantissa.error();
    }
    first = *mantissa;
    return exponent;
}

/** Consumes one exact document number, including tag-4 native/bignum mantissas.
 */
template <class Number, class Reader, class Context>
basic_result<Number, typename Reader::traits_type> read_document_number(
    Reader& reader, basic_event_view<typename Reader::traits_type> first, Context const& context) {
    if (first.type() == event_kind::floating_point) {
        return read_document_float<Number>(reader, first);
    }
    std::int64_t exponent = 0;
    const bool fraction = first.type() == event_kind::tag && *first.as_uint64() == 4;
    if (fraction) {
        const auto power = read_document_exponent(reader, first);
        if (!power) {
            return power.error();
        }
        exponent = *power;
    }
    std::array<std::uint8_t, 64> local{};
    document_coefficient coefficient{
        context.number_workspace.size() > local.size() ? context.number_workspace
                                                       : std::span<std::uint8_t>(local),
    };
    auto negative = document_mantissa(reader, first, coefficient);
    if (!negative) {
        return negative.error();
    }
    if (fraction) {
        auto ending = document_next(reader);
        if (!ending) {
            return ending.error();
        }
        if (ending->type() != event_kind::end_array || *ending->as_uint64() != 2) {
            return reader.failure(errc::invalid_tag_content);
        }
    }
    const auto digits = coefficient.normalized(*negative, exponent);
    if (!digits) {
        return reader.failure(errc::number_out_of_range);
    }
    const auto value = exact_document_number<Number>(*digits);
    if (!value) {
        return reader.failure(errc::number_out_of_range);
    }
    return *value;
}

/** Consumes the selected exact date representation, rejecting any mismatched
 * tag or precision.
 */
template <class Reader, class Context>
basic_result<webcpp::document::date_ms, typename Reader::traits_type> read_document_date(
    Reader& reader, std::uint64_t tag, Context const& context) {
    using adapters::date_mapping;
    if (context.dates == date_mapping::disabled ||
        (tag == 0 && context.dates != date_mapping::utc_rfc3339) ||
        (tag == 1 && context.dates != date_mapping::epoch_seconds_exact)) {
        return reader.failure(errc::unsupported_representation);
    }
    auto content = document_next(reader);
    if (!content) {
        return content.error();
    }
    std::optional<std::int64_t> milliseconds;
    if (tag == 0) {
        if (content->type() != event_kind::begin_text) {
            return reader.failure(errc::invalid_tag_content);
        }
        auto bytes = document_blob(reader, event_kind::begin_text, context.string_workspace);
        if (!bytes) {
            return bytes.error();
        }
        milliseconds =
            parse_document_date({reinterpret_cast<char const*>(bytes->data()), bytes->size()});
    } else if (content->type() == event_kind::floating_point) {
        milliseconds = document_epoch_milliseconds(*content->as_float_bits());
    } else if (content->type() == event_kind::unsigned_integer ||
               content->type() == event_kind::negative_integer) {
        const bool negative = content->type() == event_kind::negative_integer;
        const auto argument = *content->as_uint64();
        const auto limit =
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()) / 1000;
        if (argument <= limit && (!negative || argument < limit)) {
            const auto seconds = negative ? -static_cast<std::int64_t>(argument) - 1
                                          : static_cast<std::int64_t>(argument);
            milliseconds = seconds * 1000;
        }
    } else {
        return reader.failure(errc::invalid_tag_content);
    }
    if (!milliseconds) {
        return reader.failure(errc::number_out_of_range);
    }
    return webcpp::document::date_ms{std::chrono::milliseconds{*milliseconds}};
}

/** Builds a document with explicit frames and only public result-returning
 * mutation APIs. */
template <class DocumentTraits, class Storage, class Reader>
class document_reader {
    using traits = Reader::traits_type;
    using document_type = webcpp::document::basic_document<DocumentTraits, Storage>;
    using handle = webcpp::document::basic_value<DocumentTraits, Storage>;
    using event_type = basic_event_view<traits>;

    /** One open mutable container and the destination selected by its last map
     * key. */
    struct frame {
        std::optional<handle> value{};
        std::uint64_t index{};
        bool map{}, key = true;
        std::optional<handle> target{};
    };

    /** Borrowed source, destination, and explicit mapping/scratch policy. */
    Reader& reader_;
    document_type& output_;
    adapters::document_context<DocumentTraits, Storage> context_;
    /** Fixed traversal state; mutable handles are rebound through
     * optional::emplace. */
    std::array<frame, traits::max_depth> stack_{};
    std::size_t used_{};
    bool root_complete_{};

    /** Maps a document mutation error into the active CBOR conversion position.
     */
    [[nodiscard]] basic_result<void, traits> stored(
        webcpp::document::result<void> const& result) const {
        if (!result) {
            return reader_.failure(document_error(result.error()));
        }
        return {};
    }

    /** Reads and inserts a unique text key, retaining the inserted node rather
     * than its spelling.
     */
    basic_result<void, traits> key(event_kind type) {
        if (type != event_kind::begin_text) {
            return reader_.failure(errc::unsupported_representation);
        }
        const auto bytes = document_blob(reader_, type, context_.string_workspace);
        if (!bytes) {
            return bytes.error();
        }
        const std::string_view text{reinterpret_cast<char const*>(bytes->data()), bytes->size()};
        auto& parent = stack_[used_ - 1];
        if (!parent.value) {
            return reader_.failure(errc::invalid_state);
        }
        auto object = parent.value->as_object();
        if (!object) {
            return reader_.failure(document_error(object.error()));
        }
        auto inserted = object->insert(text, nullptr);
        if (!inserted) {
            return reader_.failure(document_error(inserted.error()));
        }
        if (!inserted->second) {
            return reader_.failure(errc::duplicate_key);
        }
        parent.target.emplace(inserted->first->second);
        parent.key = false;
        return {};
    }

    /** Selects a fresh child handle without assigning through an existing mutable
     * handle. */
    basic_result<handle, traits> target() {
        if (used_ == 0) {
            if (root_complete_) {
                return reader_.failure(errc::trailing_data);
            }
            return output_.root();
        }
        auto& parent = stack_[used_ - 1];
        if (parent.map) {
            if (!parent.target) {
                return reader_.failure(errc::invalid_state);
            }
            parent.key = true;
            ++parent.index;
            return *parent.target;
        }
        if (!parent.value) {
            return reader_.failure(errc::invalid_state);
        }
        const auto appended = parent.value->push(nullptr);
        if (!appended) {
            return reader_.failure(document_error(appended.error()));
        }
        return (*parent.value)[parent.index++];
    }

    /** Consumes exact native or tagged numbers before storing their configured
     * representation. */
    basic_result<void, traits> number(handle destination, event_type const& event) {
        const auto value =
            read_document_number<typename DocumentTraits::number>(reader_, event, context_);
        if (!value) {
            return value.error();
        }
        return stored(destination.set(*value));
    }

    /** Joins only fragmented strings that require the caller's explicit
     * workspace. */
    basic_result<void, traits> blob(handle destination, event_kind type) {
        const auto bytes = document_blob(reader_, type, context_.string_workspace);
        if (!bytes) {
            return bytes.error();
        }
        if (type == event_kind::begin_text) {
            return stored(destination.set(
                std::string_view(reinterpret_cast<char const*>(bytes->data()), bytes->size())));
        }
        return stored(destination.set(std::as_bytes(*bytes)));
    }

    /** Applies the explicitly supported date and exact-number tag mappings. */
    basic_result<void, traits> tagged(handle destination, event_type const& event) {
        const auto tag = event.as_uint64();
        if (!tag) {
            return tag.error();
        }
        if (*tag <= 1) {
            const auto value = read_document_date(reader_, *tag, context_);
            if (!value) {
                return value.error();
            }
            return stored(destination.set(*value));
        }
        if (*tag == 2 || *tag == 3 || *tag == 4) {
            return number(destination, event);
        }
        return reader_.failure(errc::unsupported_representation);
    }

    /** Assigns one complete scalar or initializes one new container. */
    basic_result<void, traits> assign(handle destination, event_type const& event) {
        namespace doc = webcpp::document;
        switch (event.type()) {
            case event_kind::begin_array: return stored(destination.set(doc::array{}));
            case event_kind::begin_map: return stored(destination.set(doc::object{}));
            case event_kind::null: return stored(destination.set(nullptr));
            case event_kind::boolean: {
                const auto value = event.as_bool();
                if (!value) {
                    return value.error();
                }
                return stored(destination.set(*value));
            }
            case event_kind::begin_text:
            case event_kind::begin_bytes: return blob(destination, event.type());
            case event_kind::unsigned_integer:
            case event_kind::negative_integer:
            case event_kind::floating_point: return number(destination, event);
            case event_kind::tag: return tagged(destination, event);
            default: return reader_.failure(errc::unsupported_representation);
        }
    }

    /** Records a new container frame only after its destination mutation
     * succeeds. */
    basic_result<void, traits> consume(event_type const& event) {
        const auto destination = target();
        if (!destination) {
            return destination.error();
        }
        const auto assigned = assign(*destination, event);
        if (!assigned) {
            return assigned.error();
        }
        const auto type = event.type();
        if (type == event_kind::begin_array || type == event_kind::begin_map) {
            if (used_ == stack_.size()) {
                return reader_.failure(errc::depth_limit, error_stage::resource);
            }
            auto& next = stack_[used_++];
            next.value.emplace(*destination);
            next.index = 0;
            next.map = type == event_kind::begin_map;
            next.key = true;
            next.target.reset();
        } else if (used_ == 0) {
            root_complete_ = true;
        }
        return {};
    }

    /** Closes one complete container without recursive parent calls. */
    basic_result<void, traits> close() {
        if (used_ == 0) {
            return reader_.failure(errc::invalid_state);
        }
        --used_;
        if (used_ == 0) {
            root_complete_ = true;
        }
        return {};
    }

public:
    /** Binds an already constructed document and its explicit conversion context.
     */
    document_reader(Reader& reader, document_type& output,
                    adapters::document_context<DocumentTraits, Storage> context)
        : reader_(reader), output_(output), context_(context) {}

    /** Materializes one document while retaining all partial nodes in its image.
     */
    basic_result<void, traits> run() {
        for (;;) {
            const auto event = document_next(reader_);
            if (!event) {
                return event.error();
            }
            const auto type = event->type();
            if (type == event_kind::document_begin) {
                continue;
            }
            if (type == event_kind::document_end) {
                if (!root_complete_ || used_ != 0) {
                    return reader_.failure(errc::invalid_state);
                }
                return {};
            }
            basic_result<void, traits> result;
            if (type == event_kind::end_array || type == event_kind::end_map) {
                result = close();
            } else if (used_ != 0 && stack_[used_ - 1].map && stack_[used_ - 1].key) {
                result = key(type);
            } else {
                result = consume(*event);
            }
            if (!result) {
                return result.error();
            }
        }
    }
};

/** Builds one owned/external document using only public result-returning APIs.
 */
template <class DocumentTraits, class Storage, class Reader, class Context>
basic_result<webcpp::document::basic_document<DocumentTraits, Storage>,
             typename Reader::traits_type>
read_document(Reader& reader, Context const& supplied) {
    namespace doc = webcpp::document;
    using document_type = doc::basic_document<DocumentTraits, Storage>;
    const auto context = document_settings<DocumentTraits, Storage>(supplied);
    auto made = [&] {
        if constexpr (std::same_as<Storage, doc::owned>) {
            return document_type::create(context.max_bytes);
        } else {
            return doc::format<DocumentTraits>(context.backing);
        }
    }();
    if (!made) {
        return reader.failure(document_error(made.error()), error_stage::resource);
    }
    document_reader<DocumentTraits, Storage, Reader> consumer(reader, *made, context);
    const auto result = consumer.run();
    if (!result) {
        return result.error();
    }
    return std::move(*made);
}

/** Reads one Unicode scalar from UTF-16, rejecting unpaired surrogates. */
inline std::optional<std::uint32_t> document_codepoint(std::u16string_view value, std::size_t& at) {
    const auto first = static_cast<std::uint32_t>(value[at++]);
    if (first < 0xd800 || first > 0xdfff) {
        return first;
    }
    if (first > 0xdbff || at == value.size()) {
        return {};
    }
    const auto second = static_cast<std::uint32_t>(value[at++]);
    if (second < 0xdc00 || second > 0xdfff) {
        return {};
    }
    return 0x10000U + ((first - 0xd800U) << 10U) + (second - 0xdc00U);
}

/** Returns the encoded width of a validated Unicode scalar. */
inline unsigned document_utf8_width(std::uint32_t cp) noexcept {
    if (cp < 0x80) {
        return 1;
    }
    if (cp < 0x800) {
        return 2;
    }
    if (cp < 0x10000) {
        return 3;
    }
    return 4;
}

/** One Unicode scalar encoded in fixed local storage. */
struct document_utf8_scalar {
    /** Fixed storage for the encoded bytes. */
    std::array<char, 4> bytes{};
    /** Number of initialized encoded bytes. */
    std::size_t size{};
};

/** Encodes one already validated Unicode scalar without a temporary string. */
inline document_utf8_scalar encode_document_scalar(std::uint32_t cp) noexcept {
    document_utf8_scalar result{};
    result.size = document_utf8_width(cp);
    if (result.size == 1) {
        result.bytes[0] = static_cast<char>(cp);
        return result;
    }
    constexpr std::array<unsigned, 5> prefix{0, 0, 0xc0U, 0xe0U, 0xf0U};
    result.bytes[0] = static_cast<char>(prefix[result.size] | (cp >> (6U * (result.size - 1))));
    for (std::size_t i = 1; i < result.size; ++i) {
        result.bytes[i] = static_cast<char>(0x80U | ((cp >> (6U * (result.size - 1 - i))) & 0x3fU));
    }
    return result;
}

/** Computes the exact UTF-8 byte length before a definite string header is
 * emitted. */
template <class String>
std::optional<std::size_t> document_text_size(String value) {
    if constexpr (std::same_as<String, std::string_view>) {
        return value.size();
    } else {
        std::size_t length = 0;
        std::size_t at = 0;
        while (at < value.size()) {
            auto cp = document_codepoint(value, at);
            if (!cp) {
                return {};
            }
            const unsigned count = document_utf8_width(*cp);
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            if (length > (std::numeric_limits<std::size_t>::max)() - count) {
                return {};
            }
            length += count;
        }
        return length;
    }
}

/** Compares Unicode scalar sequences in their UTF-8 lexicographic order. */
template <class String>
bool document_text_less(String a, String b) {
    if constexpr (std::same_as<String, std::string_view>) {
        return a < b;
    } else {
        std::size_t left = 0;
        std::size_t right = 0;
        while (left < a.size() && right < b.size()) {
            const auto ac = document_codepoint(a, left);
            const auto bc = document_codepoint(b, right);
            if (!ac || !bc) {
                return ac.has_value() < bc.has_value();
            }
            if (*ac != *bc) {
                return *ac < *bc;
            }
        }
        return left == a.size() && right != b.size();
    }
}

/** Streams UTF-16 as UTF-8 without constructing an intermediate string. */
template <class Encoder, class String>
basic_result<void, typename Encoder::traits_type> write_document_text(Encoder& encoder,
                                                                      String value) {
    if constexpr (std::same_as<String, std::string_view>) {
        return encoder.text(value);
    } else {
        auto length = document_text_size(value);
        if (!length) {
            return failure<typename Encoder::traits_type>(errc::invalid_utf8,
                                                          error_stage::conversion);
        }
        auto result = encoder.begin_text(*length);
        if (!result) {
            return result.error();
        }
        std::size_t at = 0;
        while (at < value.size()) {
            const auto cp = document_codepoint(value, at);
            if (!cp) {
                return failure<typename Encoder::traits_type>(errc::invalid_utf8,
                                                              error_stage::conversion);
            }
            const auto encoded = encode_document_scalar(*cp);
            result = encoder.text_part(std::string_view(encoded.bytes.data(), encoded.size));
            if (!result) {
                return result.error();
            }
        }
        return encoder.end_text();
    }
}

/** Streams immutable document handles with fixed traversal frames. */
template <class DocumentTraits, class Storage, class Encoder, class Context>
class document_writer {
    using traits = Encoder::traits_type;
    using handle = webcpp::document::basic_const_value<DocumentTraits, Storage>;
    using text_view =
        std::conditional_t<std::same_as<typename DocumentTraits::string, webcpp::document::utf16>,
                           std::u16string_view, std::string_view>;
    using entry_iterator = decltype(std::declval<handle>().entries().begin());
    using value_iterator = decltype(std::declval<handle>().begin());

    /** One open container and its optional simultaneous map-order slice. */
    struct frame {
        handle value{};
        entry_iterator entry{};
        value_iterator element{};
        std::size_t index{}, count{}, order_begin{};
        bool map{}, sorted{};
    };

    /** Borrowed encoder, mapping policies and caller-owned scratch. */
    Encoder& encoder_;
    adapters::document_context<DocumentTraits, Storage> context_;
    bool deterministic_{};
    /** Explicit traversal state, independent of the C++ call stack. */
    std::array<frame, traits::max_depth> stack_{};
    std::size_t used_{}, order_used_{};

    /** Reports a conversion failure at the currently visited key or value. */
    [[nodiscard]] basic_diagnostic<traits> failed(errc code, bool key = false) const {
        auto diagnostic = failure<traits>(code, error_stage::conversion);
        for (std::size_t i = 0; i < used_; ++i) {
            auto relation = path_kind::array_element;
            if (stack_[i].map) {
                relation = key && i + 1 == used_ ? path_kind::map_key : path_kind::map_value;
            }
            diagnostic.append({.kind = relation, .index = stack_[i].index});
        }
        return diagnostic;
    }

    /** Chooses native integers or the exact configured numeric representation. */
    basic_result<void, traits> number(handle const& current) {
        if (context_.numbers == adapters::document_number_mapping::prefer_integer) {
            const auto value = current.template get<std::int64_t>();
            if (value) {
                return write_document_integer(encoder_, *value);
            }
            const auto unsigned_value = current.template get<std::uint64_t>();
            if (unsigned_value) {
                return encoder_.unsigned_integer(*unsigned_value);
            }
        }
        using number_type = DocumentTraits::number;
        const auto value = current.template get<number_type>();
        if (!value) {
            return failed(document_error(value.error()));
        }
        if constexpr (std::same_as<number_type, double>) {
            return encoder_.floating_point({
                .width = float_width::binary64,
                .bits = std::bit_cast<std::uint64_t>(*value),
            });
        } else {
            using codec = webcpp::document::number_codec<number_type>;
            if (!codec::finite(*value)) {
                return failed(errc::number_out_of_range);
            }
            return write_document_decimal(
                encoder_, codec::digits(*value),
                context_.numbers == adapters::document_number_mapping::prefer_integer);
        }
    }

    /** Writes an exact date according to the explicit tag-0 or tag-1 mapping. */
    basic_result<void, traits> date(handle const& current) {
        const auto value = current.template get<webcpp::document::date_ms>();
        if (!value) {
            return failed(document_error(value.error()));
        }
        const auto milliseconds = value->time_since_epoch().count();
        if (context_.dates == adapters::date_mapping::disabled) {
            return failed(errc::unsupported_representation);
        }
        if (context_.dates == adapters::date_mapping::utc_rfc3339) {
            const auto text = document_date_text(milliseconds);
            if (!text) {
                return failed(errc::number_out_of_range);
            }
            const auto tag = encoder_.tag(0);
            if (!tag) {
                return tag.error();
            }
            return encoder_.text(std::string_view(text->data(), text->size()));
        }
        const auto tag = encoder_.tag(1);
        if (!tag) {
            return tag.error();
        }
        if (milliseconds % 1000 == 0) {
            return write_document_integer(encoder_, milliseconds / 1000);
        }
        const auto bits = document_epoch_bits(milliseconds);
        if (!bits) {
            return failed(errc::number_out_of_range);
        }
        return encoder_.floating_point(*bits);
    }

    /** Writes one non-container handle without retaining borrowed scalar data. */
    basic_result<void, traits> scalar(handle const& current) {
        namespace doc = webcpp::document;
        switch (current.kind()) {
            case doc::kind::null: return encoder_.null();
            case doc::kind::boolean: {
                const auto value = current.template get<bool>();
                if (!value) {
                    return failed(document_error(value.error()));
                }
                return encoder_.boolean(*value);
            }
            case doc::kind::number: return number(current);
            case doc::kind::date: return date(current);
            case doc::kind::string: {
                const auto value = current.template get<text_view>();
                if (!value) {
                    return failed(document_error(value.error()));
                }
                if (!document_text_size(*value)) {
                    return failed(errc::invalid_utf8);
                }
                return write_document_text(encoder_, *value);
            }
            case doc::kind::bytes: {
                const auto value = current.template get<std::span<const std::byte>>();
                if (!value) {
                    return failed(document_error(value.error()));
                }
                return encoder_.bytes(
                    {reinterpret_cast<std::uint8_t const*>(value->data()), value->size()});
            }
            default: return failed(errc::unsupported_representation);
        }
    }

    /** Compares previously validated map keys by their preferred UTF-8 CBOR
     * encoding. */
    static bool key_less(adapters::document_order_entry<DocumentTraits, Storage> const& a,
                         adapters::document_order_entry<DocumentTraits, Storage> const& b) {
        const auto left = document_text_size(a.first);
        const auto right = document_text_size(b.first);
        // prepare_order validates every key before sorting this immutable range.
        if (!left || !right) {
            return left.has_value() < right.has_value();
        }
        if (*left != *right) {
            return *left < *right;
        }
        return document_text_less(a.first, b.first);
    }

    /** Reserves and fills the caller's records for one deterministic object. */
    basic_result<void, traits> prepare_order(frame const& next) {
        if (!next.sorted) {
            return {};
        }
        if (next.count > context_.map_order.size() - order_used_) {
            return failed(errc::workspace_too_small);
        }
        const auto scratch = context_.map_order.subspan(order_used_, next.count);
        std::size_t i = 0;
        for (auto const entry : next.value.entries()) {
            if (!document_text_size(entry.first)) {
                return failed(errc::invalid_utf8, true);
            }
            scratch[i++] = entry;
        }
        std::sort(scratch.begin(), scratch.end(), key_less);
        order_used_ += next.count;
        return {};
    }

    /** Selects a child and writes its text key before descending into an object
     * value. */
    basic_result<handle, traits> child(frame const& parent) {
        if (!parent.map) {
            return *parent.element;
        }
        const auto entry =
            parent.sorted ? context_.map_order[parent.order_begin + parent.index] : *parent.entry;
        if (!document_text_size(entry.first)) {
            return failed(errc::invalid_utf8, true);
        }
        const auto written = write_document_text(encoder_, entry.first);
        if (!written) {
            return written.error();
        }
        return entry.second;
    }

    /** Opens one container and selects its first child, or closes an empty
     * container. */
    basic_result<bool, traits> open(handle& current) {
        const bool map = current.kind() == webcpp::document::kind::object;
        const auto count = current.size();
        const auto begun = map ? encoder_.begin_map(count) : encoder_.begin_array(count);
        if (!begun) {
            return begun.error();
        }
        if (count == 0) {
            const auto closed = map ? encoder_.end_map() : encoder_.end_array();
            if (!closed) {
                return closed.error();
            }
            return false;
        }
        if (used_ == stack_.size()) {
            return failed(errc::depth_limit);
        }
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        if (count > (std::numeric_limits<std::size_t>::max)()) {
            return failed(errc::size_limit);
        }
        const frame next{
            .value = current,
            .entry = current.entries().begin(),
            .element = current.begin(),
            .count = static_cast<std::size_t>(count),
            .order_begin = order_used_,
            .map = map,
            .sorted = map && deterministic_,
        };
        const auto ordered = prepare_order(next);
        if (!ordered) {
            return ordered.error();
        }
        stack_[used_++] = next;
        const auto first = child(stack_[used_ - 1]);
        if (!first) {
            return first.error();
        }
        current = *first;
        return true;
    }

    /** Advances sibling iterators and releases complete ordering slices while
     * unwinding. */
    basic_result<bool, traits> advance(handle& current) {
        while (used_ != 0) {
            auto& parent = stack_[used_ - 1];
            if (++parent.index < parent.count) {
                if (parent.map) {
                    if (!parent.sorted) {
                        ++parent.entry;
                    }
                } else {
                    ++parent.element;
                }
                const auto next = child(parent);
                if (!next) {
                    return next.error();
                }
                current = *next;
                return true;
            }
            const auto closed = parent.map ? encoder_.end_map() : encoder_.end_array();
            if (!closed) {
                return closed.error();
            }
            if (parent.sorted) {
                order_used_ = parent.order_begin;
            }
            --used_;
        }
        return false;
    }

public:
    /** Binds the output writer and the explicit document mapping policy. */
    document_writer(Encoder& encoder, Context const& context)
        : encoder_(encoder),
          context_(document_settings<DocumentTraits, Storage>(context)),
          deterministic_(encoder.profile() != encoding_profile::general) {}

    /** Encodes one immutable document root without recursive calls. */
    basic_result<void, traits> run(handle current) {
        for (;;) {
            const auto type = current.kind();
            if (type == webcpp::document::kind::array || type == webcpp::document::kind::object) {
                const auto opened = open(current);
                if (!opened) {
                    return opened.error();
                }
                if (*opened) {
                    continue;
                }
            } else {
                const auto written = scalar(current);
                if (!written) {
                    return written.error();
                }
            }
            const auto next = advance(current);
            if (!next) {
                return next.error();
            }
            if (!*next) {
                return {};
            }
        }
    }
};

/** Encodes a readable handle with fixed frames and caller-owned deterministic
 * ordering records. */
template <class DocumentTraits, class Storage, class Encoder, class Context>
basic_result<void, typename Encoder::traits_type> write_document(
    Encoder& encoder, webcpp::document::basic_const_value<DocumentTraits, Storage> const& current,
    Context const& context) {
    document_writer<DocumentTraits, Storage, Encoder, Context> writer(encoder, context);
    return writer.run(current);
}
}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor {
/** Direct mapping of an owned or externally backed document.
 @tparam DocumentTraits Document representation policy.
 @tparam Storage Document image ownership policy.
*/
template <class DocumentTraits, class Storage>
struct value_traits<webcpp::document::basic_document<DocumentTraits, Storage>> {
    /** Writes the immutable root directly.
     @tparam Encoder Bounded event encoder.
     @tparam Context Mapping and workspace settings.
     @param encoder Output event writer.
     @param value Source document, unchanged throughout sizing and writing.
     @param context Explicit mapping policy and scratch.
     @return Success or a native conversion/encoding diagnostic.
    */
    template <class Encoder, class Context>
    static basic_result<void, typename Encoder::traits_type> write(
        Encoder& encoder, webcpp::document::basic_document<DocumentTraits, Storage> const& value,
        Context const& context)
        requires(std::same_as<Context, empty_context> ||
                 std::same_as<Context, adapters::document_context<DocumentTraits, Storage>>)
    {
        return detail::write_document(encoder, value.root(), context);
    }

    /** Builds a complete document with exact configured representations.
     @tparam Reader Complete input's pull event reader.
     @tparam Context Matching construction and mapping settings.
     @param reader Source event stream.
     @param context Owned capacity or external image and scratch.
     @return A complete document or a native diagnostic; external failures publish
     no document.
    */
    template <class Reader, class Context>
    static basic_result<webcpp::document::basic_document<DocumentTraits, Storage>,
                        typename Reader::traits_type>
    read(Reader& reader, Context const& context)
        requires(std::same_as<Context, adapters::document_context<DocumentTraits, Storage>> ||
                 (std::same_as<Context, empty_context> &&
                  std::same_as<Storage, webcpp::document::owned>))
    {
        return detail::read_document<DocumentTraits, Storage>(reader, context);
    }
};

/** Encoding-only adaptation of an immutable readable document handle.
 @tparam DocumentTraits Document representation policy.
 @tparam Storage Document image ownership policy.
*/
template <class DocumentTraits, class Storage>
struct value_traits<webcpp::document::basic_const_value<DocumentTraits, Storage>> {
    /** Writes the borrowed subtree without cloning it.
     @tparam Encoder Bounded event encoder.
     @tparam Context Mapping and workspace settings.
     @param encoder Output event writer.
     @param value Readable source handle.
     @param context Explicit mapping policy and scratch.
     @return Success or a native diagnostic.
    */
    template <class Encoder, class Context>
    static basic_result<void, typename Encoder::traits_type> write(
        Encoder& encoder, webcpp::document::basic_const_value<DocumentTraits, Storage> const& value,
        Context const& context)
        requires(std::same_as<Context, empty_context> ||
                 std::same_as<Context, adapters::document_context<DocumentTraits, Storage>>)
    {
        return detail::write_document(encoder, value, context);
    }
};

/** Encoding-only adaptation of a mutable handle through its read-only public
 base.
 @tparam DocumentTraits Document representation policy.
 @tparam Storage Document image ownership policy.
*/
template <class DocumentTraits, class Storage>
struct value_traits<webcpp::document::basic_value<DocumentTraits, Storage>>
    : value_traits<webcpp::document::basic_const_value<DocumentTraits, Storage>> {};
}  // namespace webcpp::data_formats::cbor
#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_DOCUMENT_HPP
