// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_WIRE_SCANNER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_WIRE_SCANNER_HPP

#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/header.hpp>
#include <webcpp/data_formats/cbor/detail/profile.hpp>
#include <webcpp/data_formats/cbor/detail/utf8.hpp>

#include <boost/container/static_vector.hpp>

#include <concepts>

namespace webcpp::data_formats::cbor::detail {

/** Identifies the container kinds that consume structural depth. */
inline bool is_container(header const& value) noexcept {
    return value.major == 4 || value.major == 5;
}

/** Checks opening a container against its inherited structural depth. */
template <class Traits>
inline basic_result<void, Traits> check_depth(header const& value, std::size_t depth,
                                              read_options const& options) {
    if (is_container(value) && depth >= options.max_depth.value_or(Traits::max_depth)) {
        return failure<Traits>(errc::depth_limit, error_stage::resource, value.type_offset,
                               value.start);
    }
    return {};
}

/** A bounded structural traversal with no recursive calls or payload ownership. */
template <class Traits, class Input = bytes_view>
class wire_scanner {
    /** One open array, map or indefinite string. */
    struct frame {
        /** Recognized parent header. */
        header value{};
        /** Number of completed elements, pairs or chunks. */
        std::uint64_t index{};
        /** Whether a map key has completed without its value. */
        bool value_pending{};
        /** Concatenated payload bytes of an indefinite string. */
        std::size_t string_bytes{};
        /** Current and previous complete map-key boundaries in the immutable input. */
        std::size_t key_start{}, previous_start{}, previous_end{};
    };

    /** Immutable original bytes for physical diagnostics. */
    Input const& input_;
    /** The traversal's resource policy. */
    read_options options_;
    /** Selected additional checks. */
    validation_options validation_;
    /** Shared examined-header budget. */
    traversal_state& work_;
    /** Construct only open frames, including the possible terminal indefinite string. */
    boost::container::static_vector<frame, Traits::max_depth + 1> stack_;
    /** Inherited and currently open container levels. */
    std::size_t depth_{};
    /** Next unconsumed physical position. */
    std::size_t position_{};

    /** Adds the currently visited child positions without replacing the original error. */
    [[nodiscard]] basic_diagnostic<Traits> located(basic_diagnostic<Traits> error) const noexcept {
        for (std::size_t i = 0; i < stack_.size(); ++i) {
            auto const& parent = stack_[i];
            auto relation = path_kind::string_chunk;
            if (parent.value.major == 4) {
                relation = path_kind::array_element;
            } else if (parent.value.major == 5) {
                relation = parent.value_pending ? path_kind::map_value : path_kind::map_key;
            }
            error.append({relation, parent.index});
        }
        return error;
    }

    /** Checks a definite payload before exposing its end. */
    basic_result<void, Traits> payload(header const& value) {
        if (value.argument > options_.max_string_bytes ||
            // NOLINTNEXTLINE(readability-redundant-parentheses)
            value.argument > (std::numeric_limits<std::size_t>::max)()) {
            return located(failure<Traits>(errc::size_limit, error_stage::resource,
                                           value.type_offset, value.start));
        }
        const auto length = static_cast<std::size_t>(value.argument);
        if (length > input_.size() - value.payload) {
            return located(failure<Traits>(errc::unexpected_eof, error_stage::syntax, input_.size(),
                                           value.start));
        }
        const std::size_t end = value.payload + length;
        if (value.major == 3 && validation_.utf8) {
            utf8_state utf8;
            if constexpr (std::same_as<Input, bytes_view>) {
                const auto checked = utf8.push_span(input_.subspan(value.payload, length));
                if (checked != length) {
                    return located(failure<Traits>(errc::invalid_utf8, error_stage::text,
                                                   value.payload + checked, value.start));
                }
            } else {
                for (std::size_t i = value.payload; i < end; ++i) {
                    const auto byte = input_[i];
                    if (auto const* error = input_error<Traits>(input_)) {
                        return located(*error);
                    }
                    if (!utf8.push(byte)) {
                        return located(
                            failure<Traits>(errc::invalid_utf8, error_stage::text, i, value.start));
                    }
                }
            }
            if (!utf8.complete()) {
                return located(
                    failure<Traits>(errc::invalid_utf8, error_stage::text, end, value.start));
            }
        }
        position_ = end;
        return {};
    }

    /** Opens a container/string or finishes a scalar/definite string immediately. */
    basic_result<bool, Traits> visit(header const& value) {
        if (validation_.profile && *validation_.profile != encoding_profile::general &&
            !preferred_header(input_, value)) {
            return located(failure<Traits>(errc::non_deterministic_encoding,
                                           error_stage::validation, value.type_offset,
                                           value.start));
        }
        const auto depth = check_depth<Traits>(value, depth_, options_);
        if (!depth) {
            return located(depth.error());
        }
        position_ = value.payload;
        if (is_container(value) || ((value.major == 2 || value.major == 3) && value.indefinite)) {
            if (stack_.size() == stack_.capacity()) {
                return located(failure<Traits>(errc::depth_limit, error_stage::resource,
                                               value.type_offset, value.start));
            }
            stack_.push_back(frame{value});
            if (is_container(value)) {
                ++depth_;
            }
            return false;
        }
        if (value.major == 2 || value.major == 3) {
            const auto checked = payload(value);
            if (!checked) {
                return checked.error();
            }
        }
        return true;
    }

    /** Records one complete child, preserving map pair boundaries. */
    basic_result<void, Traits> complete_child() {
        auto& parent = stack_.back();
        if (parent.value.major == 5 && !parent.value_pending) {
            if (validation_.profile && *validation_.profile != encoding_profile::general &&
                parent.previous_end != 0 &&
                compare_keys(input_.subspan(parent.previous_start,
                                            parent.previous_end - parent.previous_start),
                             input_.subspan(parent.key_start, position_ - parent.key_start),
                             *validation_.profile) >= 0) {
                return located(failure<Traits>(errc::non_deterministic_encoding,
                                               error_stage::validation, parent.key_start,
                                               parent.key_start));
            }
            parent.previous_start = parent.key_start;
            parent.previous_end = position_;
            parent.value_pending = true;
        } else {
            parent.value_pending = false;
            ++parent.index;
        }
        return {};
    }

    /** Reports whether the next operation closes the current frame. */
    basic_result<bool, Traits> closing() {
        auto const& parent = stack_.back();
        if (!parent.value.indefinite) {
            return parent.index == parent.value.argument && !parent.value_pending;
        }
        if (position_ == input_.size() || input_[position_] != 0xff) {
            return false;
        }
        if (parent.value.major == 5 && parent.value_pending) {
            return located(
                failure<Traits>(errc::unexpected_break, error_stage::syntax, position_, position_));
        }
        ++position_;
        return true;
    }

    /** Validates one definite chunk without permitting tags or nested indefinite chunks. */
    basic_result<void, Traits> chunk() {
        auto& parent = stack_.back();
        auto value = read_wire_header<Traits>(input_, position_, options_, work_);
        if (!value) {
            return located(value.error());
        }
        if (value->major != parent.value.major || value->indefinite) {
            return located(failure<Traits>(errc::invalid_string_chunk, error_stage::syntax,
                                           position_, position_));
        }
        if (value->argument > options_.max_string_bytes - parent.string_bytes) {
            return located(
                failure<Traits>(errc::size_limit, error_stage::resource, position_, value->start));
        }
        const auto checked = payload(*value);
        if (!checked) {
            return checked.error();
        }
        parent.string_bytes += static_cast<std::size_t>(value->argument);
        ++parent.index;
        return {};
    }

    /** Advances exactly one explicit container or string frame. */
    basic_result<void, Traits> step() {
        const auto close = closing();
        if (!close) {
            return close.error();
        }
        if (*close) {
            if (is_container(stack_.back().value)) {
                --depth_;
            }
            stack_.pop_back();
            if (!stack_.empty()) {
                const auto completed = complete_child();
                if (!completed) {
                    return completed.error();
                }
            }
            return {};
        }
        if (stack_.back().value.major < 4) {
            const auto next_chunk = chunk();
            if (!next_chunk) {
                return next_chunk.error();
            }
            return {};
        }
        auto& parent = stack_.back();
        if (parent.value.major == 5 && !parent.value_pending) {
            parent.key_start = position_;
        }
        const auto next = read_header<Traits>(input_, position_, options_, work_);
        if (!next) {
            return located(next.error());
        }
        const auto complete = visit(*next);
        if (!complete) {
            return complete.error();
        }
        if (*complete) {
            const auto completed = complete_child();
            if (!completed) {
                return completed.error();
            }
        }
        return {};
    }

public:
    /** Binds a single traversal's immutable input, limits and shared work count. */
    wire_scanner(Input const& input, read_options options, validation_options validation,
                 traversal_state& work, std::size_t inherited_depth)
        : input_(input),
          options_(options),
          validation_(validation),
          work_(work),
          depth_(inherited_depth) {}

    /** Finishes a recognized root whose header has already been charged to the work count. */
    basic_result<std::size_t, Traits> run(header const& root) {
        const auto first = visit(root);
        if (auto const* error = input_error<Traits>(input_)) {
            return located(*error);
        }
        if (!first) {
            return first.error();
        }
        if (*first) {
            return position_;
        }
        while (!stack_.empty()) {
            const auto advanced = step();
            if (auto const* error = input_error<Traits>(input_)) {
                return located(*error);
            }
            if (!advanced) {
                return advanced.error();
            }
        }
        return position_;
    }
};

}  // namespace webcpp::data_formats::cbor::detail

#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_WIRE_SCANNER_HPP
