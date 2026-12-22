// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_BOOST_JSON_HPP
#define WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_BOOST_JSON_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <boost/json.hpp>
#include <optional>
#include <webcpp/data_formats/cbor/adapters/context.hpp>
#include <webcpp/data_formats/cbor/codecs.hpp>

namespace webcpp::data_formats::cbor::adapters {
/** Explicit Boost.JSON DOM storage and deterministic map-order scratch.
 @note Storage must outlive decoded values unless storage_ptr shares ownership.
 The order span must accommodate the sum of entry counts of simultaneously open maps.
*/
struct boost_json_context {
    /** Selected DOM memory resource; default construction selects Boost.JSON's default resource. */
    boost::json::storage_ptr storage{};
    /** Exclusive caller-owned indices for deterministic map sorting, never allocated implicitly. */
    std::span<std::size_t> map_order{};
};
}  // namespace webcpp::data_formats::cbor::adapters

namespace webcpp::data_formats::cbor::detail {
/** Selects explicit JSON storage when the context provides it. */
template <class Context>
boost::json::storage_ptr json_storage(Context const& context) {
    if constexpr (requires {
                      { context.storage } -> std::convertible_to<boost::json::storage_ptr>;
                  }) {
        return context.storage;
    } else {
        return {};
    }
}

/** Selects explicit sorting indices when the context provides them. */
template <class Context>
std::span<std::size_t> json_order(Context const& context) {
    if constexpr (requires {
                      { context.map_order } -> std::convertible_to<std::span<std::size_t>>;
                  }) {
        return context.map_order;
    } else {
        return {};
    }
}

/** Borrows a JSON value or an object/array root without constructing an intermediate DOM. */
struct json_reference {
    /** Only one pointer is active; child values always use value. */
    boost::json::value const* value{};
    /** Borrowed object root when no general value owns it. */
    boost::json::object const* object{};
    /** Borrowed array root when no general value owns it. */
    boost::json::array const* array{};
    /** Constructs an empty descriptor for fixed frame storage. */
    json_reference() = default;

    /** Borrows a general JSON value. */
    explicit json_reference(boost::json::value const& v) : value(&v) {}

    /** Borrows an object root without copying its entries. */
    explicit json_reference(boost::json::object const& v) : object(&v) {}

    /** Borrows an array root without copying its elements. */
    explicit json_reference(boost::json::array const& v) : array(&v) {}

    /** Returns the active borrowed kind. */
    [[nodiscard]] boost::json::kind type() const noexcept {
        if (value != nullptr) {
            return value->kind();
        }
        return object != nullptr ? boost::json::kind::object : boost::json::kind::array;
    }

    /** Returns the active object at a checked object position. */
    [[nodiscard]] boost::json::object const& as_object() const {
        return (object != nullptr) ? *object : value->as_object();
    }

    /** Returns the active array at a checked array position. */
    [[nodiscard]] boost::json::array const& as_array() const {
        return (array != nullptr) ? *array : value->as_array();
    }
};

/** Writes a JSON tree using fixed frames and caller-owned map-order records. */
template <class Encoder, class Context>
class json_writer {
    using traits = Encoder::traits_type;

    /** One open array or object and its retained ordering slice. */
    struct frame {
        json_reference value{};
        std::size_t index{}, order_begin{}, count{};
        bool sorted{};
    };

    /** Borrowed output encoder and simultaneous deterministic ordering storage. */
    Encoder& encoder_;
    std::span<std::size_t> order_;
    bool deterministic_{};
    /** Explicit traversal frames and consumed ordering records. */
    std::array<frame, traits::max_depth> stack_{};
    std::size_t used_{}, order_used_{};

    /** Reports a resource failure at the current destination position. */
    [[nodiscard]] basic_diagnostic<traits> failure_at(errc code) const {
        auto error = failure<traits>(code, error_stage::resource);
        for (std::size_t i = 0; i < used_; ++i) {
            error.append({
                .kind = stack_[i].value.type() == boost::json::kind::array
                            ? path_kind::array_element
                            : path_kind::map_value,
                .index = stack_[i].index,
            });
        }
        return error;
    }

    /** Writes a scalar without changing the traversal stack. */
    basic_result<void, traits> scalar(json_reference current) {
        switch (current.type()) {
            case boost::json::kind::null: return encoder_.null();
            case boost::json::kind::bool_: return encoder_.boolean(current.value->as_bool());
            case boost::json::kind::int64: {
                const auto value = current.value->as_int64();
                return value < 0
                           ? encoder_.negative_integer(static_cast<std::uint64_t>(-(value + 1)))
                           : encoder_.unsigned_integer(static_cast<std::uint64_t>(value));
            }
            case boost::json::kind::uint64:
                return encoder_.unsigned_integer(current.value->as_uint64());
            case boost::json::kind::double_:
                return encoder_.floating_point({
                    .width = float_width::binary64,
                    .bits = std::bit_cast<std::uint64_t>(current.value->as_double()),
                });
            case boost::json::kind::string: {
                auto const& text = current.value->as_string();
                return encoder_.text(std::string_view(text.data(), text.size()));
            }
            default: return failure<traits>(errc::invalid_state, error_stage::conversion);
        }
    }

    /** Reserves and sorts only this open object's explicit ordering slice. */
    basic_result<void, traits> prepare_order(frame const& next) {
        if (!next.sorted) {
            return {};
        }
        if (next.count > order_.size() - order_used_) {
            return failure_at(errc::workspace_too_small);
        }
        for (std::size_t i = 0; i < next.count; ++i) {
            order_[order_used_ + i] = i;
        }
        const auto indices = order_.subspan(order_used_, next.count);
        auto const& map = next.value.as_object();
        // Preferred text keys have the same byte-length-first ordering in both RFC profiles.
        std::sort(indices.begin(), indices.end(), [&](std::size_t a, std::size_t b) {
            const auto left = map.begin()[a].key();
            const auto right = map.begin()[b].key();
            if (left.size() != right.size()) {
                return left.size() < right.size();
            }
            return left < right;
        });
        order_used_ += next.count;
        return {};
    }

    /** Emits an object's key, if present, before returning its child descriptor. */
    basic_result<json_reference, traits> child(frame const& parent) {
        if (parent.value.type() == boost::json::kind::array) {
            return json_reference(parent.value.as_array()[parent.index]);
        }
        const auto index = parent.sorted ? order_[parent.order_begin + parent.index] : parent.index;
        auto const& pair = parent.value.as_object().begin()[index];
        const auto key = pair.key();
        const auto written = encoder_.text(std::string_view(key.data(), key.size()));
        if (!written) {
            return written.error();
        }
        return json_reference(pair.value());
    }

    /** Opens a container and selects its first child, or closes an empty container. */
    basic_result<bool, traits> open(json_reference& current) {
        const bool object = current.type() == boost::json::kind::object;
        const auto count = object ? current.as_object().size() : current.as_array().size();
        const auto begun = object ? encoder_.begin_map(count) : encoder_.begin_array(count);
        if (!begun) {
            return begun.error();
        }
        if (count == 0) {
            const auto closed = object ? encoder_.end_map() : encoder_.end_array();
            if (!closed) {
                return closed.error();
            }
            return false;
        }
        if (used_ == stack_.size()) {
            return failure_at(errc::depth_limit);
        }
        const frame next{
            .value = current,
            .order_begin = order_used_,
            .count = count,
            .sorted = object && deterministic_,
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

    /** Unwinds complete containers until another child or the root's end is reached. */
    basic_result<bool, traits> advance(json_reference& current) {
        while (used_ != 0) {
            auto& parent = stack_[used_ - 1];
            if (++parent.index < parent.count) {
                const auto next = child(parent);
                if (!next) {
                    return next.error();
                }
                current = *next;
                return true;
            }
            const auto closed = parent.value.type() == boost::json::kind::object
                                    ? encoder_.end_map()
                                    : encoder_.end_array();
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
    /** Binds the encoder and optional caller-owned ordering arena. */
    json_writer(Encoder& encoder, Context const& context)
        : encoder_(encoder),
          order_(json_order(context)),
          deterministic_(encoder.profile() != encoding_profile::general) {}

    /** Streams one root without recursively invoking the C++ call stack. */
    basic_result<void, traits> run(json_reference current) {
        for (;;) {
            const auto type = current.type();
            if (type == boost::json::kind::array || type == boost::json::kind::object) {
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

/** Writes a JSON tree using fixed frames and explicit simultaneous map-order workspace. */
template <class Encoder, class Context>
basic_result<void, typename Encoder::traits_type> write_json(Encoder& encoder,
                                                             json_reference current,
                                                             Context const& context) {
    json_writer<Encoder, Context> writer(encoder, context);
    return writer.run(current);
}

/** Materializes events into Boost.JSON with explicit frames and the selected memory resource. */
template <class Reader, class Context>
class json_reader {
    using traits = Reader::traits_type;
    using event_type = basic_event_view<traits>;

    /** One container whose child values have not all arrived yet. */
    struct frame {
        std::optional<boost::json::value> container;
        std::optional<boost::json::string> key;
    };

    /** Borrowed event source and resource propagated to every materialized node. */
    Reader& reader_;
    boost::json::storage_ptr storage_;
    std::optional<event_kind> requested_;
    /** Explicit partial-value state, owned independently of the input buffer. */
    std::array<frame, traits::max_depth> stack_{};
    std::size_t used_{};
    std::optional<boost::json::value> root_;
    std::optional<boost::json::string> text_;
    bool started_{};

    /** Reports whether the next value must be a text object key. */
    [[nodiscard]] bool wants_key() const {
        if (used_ == 0) {
            return false;
        }
        auto const& parent = stack_[used_ - 1];
        return parent.container && parent.container->is_object() && !parent.key;
    }

    /** Inserts one complete value without losing the configured storage resource. */
    basic_result<void, traits> attach(boost::json::value value) {
        if (used_ == 0) {
            if (root_) {
                return reader_.failure(errc::invalid_state);
            }
            root_.emplace(std::move(value));
            return {};
        }
        auto& parent = stack_[used_ - 1];
        if (!parent.container) {
            return reader_.failure(errc::invalid_state);
        }
        if (parent.container->is_array()) {
            parent.container->as_array().push_back(std::move(value));
            return {};
        }
        if (!parent.key) {
            return reader_.failure(errc::unsupported_representation);
        }
        const auto key = boost::json::string_view(parent.key->data(), parent.key->size());
        const auto inserted = parent.container->as_object().emplace(key, std::move(value));
        if (!inserted.second) {
            return reader_.failure(errc::duplicate_key);
        }
        parent.key.reset();
        return {};
    }

    /** Rejects representations outside the selected JSON mapping before materialization. */
    basic_result<void, traits> check_start(event_kind type) {
        if (type == event_kind::tag || type == event_kind::begin_bytes ||
            type == event_kind::undefined || type == event_kind::simple) {
            return reader_.failure(errc::unsupported_representation);
        }
        if (!started_) {
            if (requested_ && type != *requested_) {
                return reader_.failure(errc::type_mismatch);
            }
            started_ = true;
        }
        const bool starting =
            type == event_kind::begin_array || type == event_kind::begin_map ||
            type == event_kind::begin_text || type == event_kind::unsigned_integer ||
            type == event_kind::negative_integer || type == event_kind::floating_point ||
            type == event_kind::boolean || type == event_kind::null;
        if (starting && wants_key() && type != event_kind::begin_text) {
            return reader_.failure(errc::unsupported_representation);
        }
        return {};
    }

    /** Opens a new array or object using one fixed traversal frame. */
    basic_result<void, traits> open(event_kind type) {
        if (used_ == stack_.size()) {
            return reader_.failure(errc::depth_limit, error_stage::resource);
        }
        auto& next = stack_[used_];
        next.key.reset();
        if (type == event_kind::begin_array) {
            next.container.emplace(boost::json::array(storage_));
        } else {
            next.container.emplace(boost::json::object(storage_));
        }
        ++used_;
        return {};
    }

    /** Transfers a closed container into its parent without copying its contents. */
    basic_result<void, traits> close() {
        if (used_ == 0) {
            return reader_.failure(errc::invalid_state);
        }
        auto& parent = stack_[--used_];
        if (!parent.container) {
            return reader_.failure(errc::invalid_state);
        }
        boost::json::value value = std::move(*parent.container);
        parent.container.reset();
        parent.key.reset();
        return attach(std::move(value));
    }

    /** Appends a borrowed text event to the owned partial string. */
    basic_result<void, traits> text_part(event_type const& event) {
        if (!text_) {
            return reader_.failure(errc::invalid_state);
        }
        const auto part = event.as_text_part();
        if (!part) {
            return part.error();
        }
        text_->append(boost::json::string_view(part->data(), part->size()));
        return {};
    }

    /** Commits a complete string as either a unique object key or a value. */
    basic_result<void, traits> end_text() {
        if (!text_) {
            return reader_.failure(errc::invalid_state);
        }
        basic_result<void, traits> result;
        if (wants_key()) {
            auto& parent = stack_[used_ - 1];
            if (!parent.container) {
                return reader_.failure(errc::invalid_state);
            }
            const auto key = boost::json::string_view(text_->data(), text_->size());
            if (parent.container->as_object().contains(key)) {
                return reader_.failure(errc::duplicate_key);
            }
            parent.key.emplace(std::move(*text_));
        } else {
            result = attach(boost::json::value(std::move(*text_)));
        }
        text_.reset();
        return result;
    }

    /** Converts a scalar event exactly or reports the unsupported destination representation. */
    basic_result<void, traits> scalar(event_type const& event) {
        switch (event.type()) {
            case event_kind::unsigned_integer: {
                const auto number = event.as_uint64();
                if (!number) {
                    return number.error();
                }
                return attach(boost::json::value(*number, storage_));
            }
            case event_kind::negative_integer: {
                const auto number = event.as_uint64();
                if (!number) {
                    return number.error();
                }
                // NOLINTNEXTLINE(readability-redundant-parentheses)
                const auto maximum = (std::numeric_limits<std::int64_t>::max)();
                if (*number > static_cast<std::uint64_t>(maximum)) {
                    return reader_.failure(errc::number_out_of_range);
                }
                return attach(
                    boost::json::value(-1 - static_cast<std::int64_t>(*number), storage_));
            }
            case event_kind::floating_point: {
                const auto number = event.as_float_bits();
                if (!number) {
                    return number.error();
                }
                return attach(boost::json::value(as_double(*number), storage_));
            }
            case event_kind::boolean: {
                const auto value = event.as_bool();
                if (!value) {
                    return value.error();
                }
                return attach(boost::json::value(*value, storage_));
            }
            case event_kind::null: return attach(boost::json::value(nullptr, storage_));
            default: return reader_.failure(errc::unsupported_representation);
        }
    }

    /** Dispatches structural and text events without nesting the main read loop. */
    basic_result<void, traits> consume(event_type const& event) {
        switch (event.type()) {
            case event_kind::begin_array:
            case event_kind::begin_map: return open(event.type());
            case event_kind::end_array:
            case event_kind::end_map: return close();
            case event_kind::begin_text: text_.emplace(storage_); return {};
            case event_kind::text_part: return text_part(event);
            case event_kind::end_text: return end_text();
            case event_kind::begin_text_chunk:
            case event_kind::end_text_chunk: return {};
            default: return scalar(event);
        }
    }

public:
    /** Binds the event source, optional root-kind requirement, and selected memory resource. */
    json_reader(Reader& reader, Context const& context, std::optional<event_kind> requested)
        : reader_(reader), storage_(json_storage(context)), requested_(requested) {}

    /** Consumes one complete document with fixed traversal depth. */
    basic_result<boost::json::value, traits> run() {
        for (;;) {
            const auto next = reader_.next();
            if (!next) {
                return next.error();
            }
            if (!next->has_value()) {
                return reader_.failure(errc::unexpected_eof);
            }
            auto const& event = next->value();
            const auto type = event.type();
            if (type == event_kind::document_begin) {
                continue;
            }
            if (type == event_kind::document_end) {
                if (!root_ || used_ != 0 || text_) {
                    return reader_.failure(errc::invalid_state);
                }
                return std::move(*root_);
            }
            const auto checked = check_start(type);
            if (!checked) {
                return checked.error();
            }
            const auto consumed = consume(event);
            if (!consumed) {
                return consumed.error();
            }
        }
    }
};

/** Materializes pull events directly into Boost.JSON using the selected resource for every node. */
template <class Reader, class Context>
basic_result<boost::json::value, typename Reader::traits_type> read_json(
    Reader& reader, Context const& context, std::optional<event_kind> requested = {}) {
    json_reader<Reader, Context> consumer(reader, context, requested);
    return consumer.run();
}
}  // namespace webcpp::data_formats::cbor::detail

namespace webcpp::data_formats::cbor {
/** Strict direct CBOR adaptation for a general Boost.JSON value. */
template <>
struct value_traits<boost::json::value> {
    /** Writes one JSON tree directly, using explicit map-order scratch in deterministic mode.
     @tparam Encoder The concrete bounded CBOR encoder.
     @tparam Context The explicit DOM/scratch context.
     @param encoder The output event writer.
     @param value The immutable JSON value.
     @param context Optional Boost.JSON storage/sort context.
     @return Success or a native mapping/output diagnostic.
    */
    template <class Encoder, class Context>
    static basic_result<void, typename Encoder::traits_type> write(Encoder& encoder,
                                                                   boost::json::value const& value,
                                                                   Context const& context) {
        return detail::write_json(encoder, detail::json_reference(value), context);
    }

    /** Reads one complete representable JSON value from pull events.
     @tparam Reader The concrete pull-event reader.
     @tparam Context The explicit JSON storage context.
     @param reader Complete-input event source.
     @param context The selected DOM memory resource.
     @return A complete value or a strict mapping diagnostic; allocator exceptions propagate.
    */
    template <class Reader, class Context>
    static basic_result<boost::json::value, typename Reader::traits_type> read(
        Reader& reader, Context const& context) {
        return detail::read_json(reader, context);
    }
};

/** Strict CBOR map adaptation for an object requested without a temporary JSON value on encode. */
template <>
struct value_traits<boost::json::object> {
    /** Writes a borrowed object directly.
     @tparam Encoder The output event writer.
     @tparam Context The explicit DOM/scratch context.
     @param encoder Bounded CBOR encoder.
     @param value Immutable JSON object.
     @param context Optional deterministic-order scratch.
     @return Success or a native diagnostic.
    */
    template <class Encoder, class Context>
    static basic_result<void, typename Encoder::traits_type> write(Encoder& encoder,
                                                                   boost::json::object const& value,
                                                                   Context const& context) {
        return detail::write_json(encoder, detail::json_reference(value), context);
    }

    /** Requires a representable map at the root.
     @tparam Reader The pull-event source.
     @tparam Context The explicit JSON storage context.
     @param reader Complete CBOR input.
     @param context Selected DOM memory resource.
     @return A complete object or root/mapping diagnostic.
    */
    template <class Reader, class Context>
    static basic_result<boost::json::object, typename Reader::traits_type> read(
        Reader& reader, Context const& context) {
        auto value = detail::read_json(reader, context, event_kind::begin_map);
        if (!value) {
            return value.error();
        }
        return std::move(value->as_object());
    }
};

/** Strict CBOR array adaptation for an array requested without a temporary JSON value on encode. */
template <>
struct value_traits<boost::json::array> {
    /** Writes a borrowed array directly.
     @tparam Encoder The output event writer.
     @tparam Context The explicit DOM/scratch context.
     @param encoder Bounded CBOR encoder.
     @param value Immutable JSON array.
     @param context Optional nested-map sorting scratch.
     @return Success or a native diagnostic.
    */
    template <class Encoder, class Context>
    static basic_result<void, typename Encoder::traits_type> write(Encoder& encoder,
                                                                   boost::json::array const& value,
                                                                   Context const& context) {
        return detail::write_json(encoder, detail::json_reference(value), context);
    }

    /** Requires a representable array at the root.
     @tparam Reader The pull-event source.
     @tparam Context The explicit JSON storage context.
     @param reader Complete CBOR input.
     @param context Selected DOM memory resource.
     @return A complete array or root/mapping diagnostic.
    */
    template <class Reader, class Context>
    static basic_result<boost::json::array, typename Reader::traits_type> read(
        Reader& reader, Context const& context) {
        auto value = detail::read_json(reader, context, event_kind::begin_array);
        if (!value) {
            return value.error();
        }
        return std::move(value->as_array());
    }
};
}  // namespace webcpp::data_formats::cbor
#endif  // WEBCPP_DATA_FORMATS_CBOR_ADAPTERS_BOOST_JSON_HPP
