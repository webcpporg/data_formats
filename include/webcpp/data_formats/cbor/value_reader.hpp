// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_VALUE_READER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_VALUE_READER_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <webcpp/data_formats/cbor/cursor.hpp>

namespace webcpp::data_formats::cbor {
/** A pull-event reader for value_traits, with owned conversion-error paths.
 @tparam Traits Fixed traversal and diagnostic capacities.
*/
template <class Traits = default_traits>
class basic_value_reader {
    /** One open event container/string and its next logical position. */
    struct frame {
        event_kind type{};
        std::uint64_t index{};
        bool value_pending{}, indefinite{};
    };

    /** Shared cursor engine over the caller's complete immutable input. */
    basic_cursor<Traits> cursor_;
    /** Bounded conversion path state, including one terminal string slot. */
    std::array<frame, Traits::max_depth + 1> stack_{};
    std::size_t used_{};
    /** Last accepted event's owned physical location/path. */
    basic_diagnostic<Traits> last_{};

    /** Records a completed value at its parent element/pair position. */
    void complete() noexcept {
        if (used_ == 0) {
            return;
        }
        auto& parent = stack_[used_ - 1];
        if (parent.type == event_kind::begin_map && !parent.value_pending) {
            parent.value_pending = true;
        } else {
            parent.value_pending = false;
            ++parent.index;
        }
    }

    /** Advances conversion path state only after a successful cursor event. */
    void observe(basic_event_view<Traits> const& event) {
        const auto type = event.type();
        const bool closing = type == event_kind::end_array || type == event_kind::end_map ||
                             type == event_kind::end_text || type == event_kind::end_bytes;
        if (closing) {
            --used_;
        }
        last_ = {};
        last_.offset = event.location().offset;
        last_.item_offset = event.location().item_offset;
        for (std::size_t i = 0; i < used_; ++i) {
            auto const& parent = stack_[i];
            if (parent.type == event_kind::begin_array) {
                last_.append({path_kind::array_element, parent.index});
            } else if (parent.type == event_kind::begin_map) {
                last_.append({
                    parent.value_pending ? path_kind::map_value : path_kind::map_key,
                    parent.index,
                });
            } else if (parent.indefinite) {
                last_.append({path_kind::string_chunk, parent.index});
            }
        }
        switch (type) {
            case event_kind::begin_array:
            case event_kind::begin_map:
            case event_kind::begin_text:
            case event_kind::begin_bytes: {
                const auto count = event.as_count();
                stack_[used_++] = {type, 0, false, !*count};
                break;
            }
            case event_kind::end_array:
            case event_kind::end_map:
            case event_kind::end_text:
            case event_kind::end_bytes:
            case event_kind::unsigned_integer:
            case event_kind::negative_integer:
            case event_kind::floating_point:
            case event_kind::boolean:
            case event_kind::null:
            case event_kind::undefined:
            case event_kind::simple: complete(); break;
            case event_kind::end_text_chunk:
            case event_kind::end_bytes_chunk: ++stack_[used_ - 1].index; break;
            default: break;
        }
    }

public:
    /** The exact fixed-capacity policy exposed to value_traits. */
    using traits_type = Traits;
    /** The reader's owned diagnostic type. */
    using diagnostic_type = basic_diagnostic<Traits>;
    /** The reader's borrowed/scalar event type. */
    using event_type = basic_event_view<Traits>;

    /** Binds complete immutable input and runtime limits.
     @param input The caller-owned encoded bytes.
     @param options Runtime traversal limits.
    */
    explicit basic_value_reader(bytes_view input, read_options options = {})
        : cursor_(input, options) {}

    /** Pulls one exact parser event, retaining its conversion-error path.
     @return An event, end, or the native parser diagnostic.
    */
    [[nodiscard]] basic_result<std::optional<event_type>, Traits> next() {
        auto event = cursor_.next();
        if (event) {
            auto const& value = *event;
            if (value.has_value()) {
                observe(*value);
            }
        }
        return event;
    }

    /** Creates a conversion failure at the most recently accepted event.
     @param code The mapping/range error.
     @param stage The conversion or semantic stage.
     @return An owned diagnostic with physical source location and bounded
     rootmost path.
    */
    [[nodiscard]] diagnostic_type failure(errc code,
                                          error_stage stage = error_stage::conversion) const {
        auto error = last_;
        error.code = make_error_code(code);
        error.stage = stage;
        return error;
    }

    /** Requires the value adapter to have consumed its complete value and
     validates framing.
     @return Success after optional document_end, or a native/unconsumed-event
     diagnostic.
    */
    [[nodiscard]] basic_result<void, Traits> finish() {
        auto remaining = next();
        if (!remaining) {
            return remaining.error();
        }
        auto const& value = *remaining;
        if (value.has_value()) {
            if (value->type() != event_kind::document_end) {
                return failure(errc::invalid_state);
            }
            remaining = next();
            if (!remaining) {
                return remaining.error();
            }
            if (*remaining) {
                return failure(errc::invalid_state);
            }
        }
        return {};
    }
};

/** Default-capacity pull-event reader for value adaptations. */
using value_reader = basic_value_reader<>;
}  // namespace webcpp::data_formats::cbor
#endif  // WEBCPP_DATA_FORMATS_CBOR_VALUE_READER_HPP
