// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_SEMANTIC_VALIDATOR_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_SEMANTIC_VALIDATOR_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <webcpp/data_formats/cbor/detail/fragment_reader.hpp>
#include <webcpp/data_formats/cbor/detail/wire_scanner.hpp>

namespace webcpp::data_formats::cbor::detail {
/** Checks the fixed calendar and clock portion of a tag-0 value. */
inline bool valid_datetime_prefix(std::array<std::uint8_t, 19> const& prefix) {
    constexpr std::string_view pattern = "0000-00-00T00:00:00";
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (pattern[i] == '0') {
            if (prefix[i] < '0' || prefix[i] > '9') {
                return false;
            }
        } else if (prefix[i] != static_cast<std::uint8_t>(pattern[i])) {
            return false;
        }
    }
    const auto two = [&](std::size_t i) {
        return (static_cast<unsigned>(prefix[i] - '0') * 10U) +
               static_cast<unsigned>(prefix[i + 1] - '0');
    };
    const auto year = (two(0) * 100U) + two(2);
    const auto month = two(5);
    const auto day = two(8);
    const std::array<unsigned, 12> days{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12 || day < 1) {
        return false;
    }
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return day <= days[month - 1] + (month == 2 && leap ? 1U : 0U) && two(11) <= 23 &&
           two(14) <= 59 && two(17) <= 60;
}

/** Reads tag-0 syntax across encoded text fragments without joining their bytes. */
template <class Traits, class Input>
class datetime_validator {
    /** Borrowed fragment traversal and its shared work budget. */
    string_reader<Traits, Input> reader_;

    /** Consumes an exact fixed-size syntax component. */
    template <std::size_t Size>
    basic_result<bool, Traits> read(std::array<std::uint8_t, Size>& bytes) {
        for (auto& byte : bytes) {
            const auto next = reader_.next();
            if (!next) {
                return next.error();
            }
            if (!next->has_value()) {
                return false;
            }
            byte = next->value();
        }
        return true;
    }

    /** Rejects any content following the timezone. */
    basic_result<bool, Traits> finish() {
        const auto next = reader_.next();
        if (!next) {
            return next.error();
        }
        return !next->has_value();
    }

    /** Checks either Z or one complete numeric timezone. */
    basic_result<bool, Traits> zone(std::uint8_t marker) {
        if (marker == 'Z') {
            return finish();
        }
        if (marker != '+' && marker != '-') {
            return false;
        }
        std::array<std::uint8_t, 5> bytes{};
        const auto present = read(bytes);
        if (!present || !*present) {
            return present;
        }
        if (bytes[2] != ':') {
            return false;
        }
        for (auto const i : {0U, 1U, 3U, 4U}) {
            if (bytes[i] < '0' || bytes[i] > '9') {
                return false;
            }
        }
        if (((bytes[0] - '0') * 10) + (bytes[1] - '0') > 23 ||
            ((bytes[3] - '0') * 10) + (bytes[4] - '0') > 59) {
            return false;
        }
        return finish();
    }

    /** Requires at least one fractional digit and passes its terminating marker to the zone. */
    basic_result<bool, Traits> fraction() {
        bool digits = false;
        for (;;) {
            const auto next = reader_.next();
            if (!next) {
                return next.error();
            }
            if (!next->has_value()) {
                return false;
            }
            const auto byte = next->value();
            if (byte < '0' || byte > '9') {
                return digits ? zone(byte) : basic_result<bool, Traits>(false);
            }
            digits = true;
        }
    }

public:
    /** Binds the structurally checked text and shared validation limits. */
    datetime_validator(Input const& input, header const& value, read_options const& options,
                       traversal_state& work)
        : reader_(input, value, options, work) {}

    /** Checks the complete RFC3339/RFC4287 spelling with bounded local state. */
    basic_result<bool, Traits> run() {
        std::array<std::uint8_t, 19> prefix{};
        const auto present = read(prefix);
        if (!present || !*present) {
            return present;
        }
        if (!valid_datetime_prefix(prefix)) {
            return false;
        }
        const auto next = reader_.next();
        if (!next) {
            return next.error();
        }
        if (!next->has_value()) {
            return false;
        }
        const auto marker = next->value();
        return marker == '.' ? fraction() : zone(marker);
    }
};

/** Validates a tag-0 text payload using bounded RFC3339/RFC4287 syntax state. */
template <class Traits, class Input>
basic_result<bool, Traits> valid_datetime(Input const& input, header const& value,
                                          read_options const& options, traversal_state& work) {
    datetime_validator<Traits, Input> validator(input, value, options, work);
    return validator.run();
}

/** Performs optional semantic checks after structural validation, with explicit embedded
 * frames. */
template <class Traits>
class semantic_validator {
    /** One open container or embedded root in the semantic walk. */
    struct frame {
        /** Container header; major 2 denotes an embedded-root continuation. */
        header value{};
        /** Complete parent extent, next child, and content end. */
        std::size_t end{}, next{}, content_end{};
        /** Observed element/pair and current map side. */
        std::uint64_t index{};
        bool value_pending{};
    };

    /** Layered borrowed input, with no joined byte-string buffer. */
    fragment_reader<Traits> input_;
    /** Operation policies and shared examined-item budget. */
    read_options options_;
    validation_options validation_;
    traversal_state& work_;
    /** Explicit combined container/embedded stack and inherited depth. */
    std::array<frame, Traits::max_depth + 1> stack_{};
    std::size_t used_{}, depth_{};

    /** Converts current logical offsets and prefixes rootmost semantic path components. */
    basic_diagnostic<Traits> located(basic_diagnostic<Traits> value) const {
        const auto suffix = value;
        if (!input_.error()) {
            if (value.offset) {
                value.offset = input_.physical(*value.offset);
            }
            if (value.item_offset) {
                value.item_offset = input_.physical(*value.item_offset);
            }
        }
        if (auto const* error = input_.error()) {
            value = *error;
        }
        value.path_size = 0;
        value.path_truncated = false;
        for (std::size_t i = 0; i < used_; ++i) {
            auto const& parent = stack_[i];
            auto relation = path_kind::map_key;
            if (parent.value.major == 2) {
                relation = path_kind::embedded_item;
            } else if (parent.value.major == 4) {
                relation = path_kind::array_element;
            } else if (parent.value_pending) {
                relation = path_kind::map_value;
            }
            value.append({.kind = relation, .index = parent.value.major == 2 ? 0 : parent.index});
        }
        for (std::size_t i = 0; i < suffix.path_size; ++i) {
            value.append(suffix.path[i]);
        }
        value.path_truncated = value.path_truncated || suffix.path_truncated;
        return value;
    }

    /** Creates a semantic rejection at an affected value's leading header. */
    basic_diagnostic<Traits> invalid(header const& value,
                                     errc code = errc::invalid_tag_content) const {
        return failure<Traits>(code, error_stage::validation, value.start, value.start);
    }

    /** Scans one already recognized value with shared bounded structural rules. */
    basic_result<std::size_t, Traits> extent(header const& value, bool text = false) {
        auto checks = validation_;
        checks.known_tags = false;
        checks.unique_keys = key_equivalence::none;
        if (text) {
            checks.utf8 = true;
        }
        wire_scanner<Traits, fragment_reader<Traits>> scanner(input_, options_, checks, work_,
                                                              depth_);
        return scanner.run(value);
    }

    /** Checks native exponent and exact integer/bignum mantissa shape. */
    basic_result<void, Traits> fraction(header const& value, std::size_t end) {
        if (value.major != 4 || (!value.indefinite && value.argument != 2)) {
            return invalid(value);
        }
        const auto stop = end - (value.indefinite ? 1 : 0);
        if (value.payload == stop) {
            return invalid(value);
        }
        const auto exponent = read_header<Traits>(input_, value.payload, options_, work_);
        if (!exponent) {
            return exponent.error();
        }
        if (exponent->tag_count != 0 || exponent->major > 1) {
            return invalid(*exponent);
        }
        const auto middle = exponent->payload;
        if (middle == stop) {
            return invalid(value);
        }
        const auto mantissa = read_header<Traits>(input_, middle, options_, work_);
        if (!mantissa) {
            return mantissa.error();
        }
        bool integer = mantissa->major <= 1 && mantissa->tag_count == 0;
        if (!integer && mantissa->major == 2 && mantissa->tag_count == 1) {
            const auto tag = read_wire_header<Traits>(input_, middle, options_, work_);
            if (!tag) {
                return tag.error();
            }
            integer = tag->argument == 2 || tag->argument == 3;
        }
        if (!integer) {
            return invalid(*mantissa);
        }
        const auto tail = extent(*mantissa);
        if (!tail) {
            return tail.error();
        }
        if (*tail != stop) {
            return invalid(value);
        }
        return {};
    }

    /** Checks the payload constraints of one supported innermost tag. */
    basic_result<bool, Traits> tag_content(header const& value, std::size_t end,
                                           std::uint64_t number) {
        if (number == 0) {
            if (value.major != 3) {
                return invalid(value);
            }
            const auto valid = valid_datetime<Traits>(input_, value, options_, work_);
            if (!valid) {
                return valid.error();
            }
            if (!*valid) {
                return invalid(value);
            }
        } else if (number == 1) {
            if (value.major > 1 && value.type != kind::floating_point) {
                return invalid(value);
            }
        } else if (number == 2 || number == 3 || number == 24) {
            if (value.major != 2) {
                return invalid(value);
            }
            return number == 24;
        } else {
            const auto valid = fraction(value, end);
            if (!valid) {
                return valid.error();
            }
        }
        return false;
    }

    /** Checks supported tags and reports whether a tag-24 payload must be entered. */
    basic_result<bool, Traits> tags(header const& value, std::size_t end) {
        if (!validation_.known_tags) {
            return false;
        }
        std::size_t position = value.start;
        while (position < value.type_offset) {
            const auto tag = read_wire_header<Traits>(input_, position, options_, work_);
            if (!tag) {
                return tag.error();
            }
            const auto number = tag->argument;
            position = tag->payload;
            if (number > 5 && number != 24) {
                continue;
            }
            if (position != value.type_offset) {
                return invalid(value);
            }
            return tag_content(value, end, number);
        }
        return false;
    }

    /** Compares complete valid text contents, independently of chunk boundaries or tag bytes.
     */
    basic_result<bool, Traits> same_text(header const& left, header const& right) {
        string_reader<Traits, fragment_reader<Traits>> first(input_, left, options_, work_);
        string_reader<Traits, fragment_reader<Traits>> second(input_, right, options_, work_);
        for (;;) {
            const auto a = first.next();
            const auto b = second.next();
            if (!a) {
                return a.error();
            }
            if (!b) {
                return b.error();
            }
            if (*a != *b) {
                return false;
            }
            if (!*a) {
                return true;
            }
        }
    }

    /** Checks the text-equivalence policy before scanning preceding map entries. */
    basic_result<void, Traits> text_key(header const& key) {
        if (key.major != 3) {
            return invalid(key, errc::unsupported_representation);
        }
        const auto valid = extent(key, true);
        if (!valid) {
            return valid.error();
        }
        return {};
    }

    /** Checks one map key against preceding keys; worst-case work is quadratic and budgeted. */
    basic_result<void, Traits> unique(header const& key, std::size_t end) {
        if (used_ == 0 || validation_.unique_keys == key_equivalence::none) {
            return {};
        }
        auto const& parent = stack_[used_ - 1];
        if (parent.value.major != 5 || parent.value_pending) {
            return {};
        }
        const bool text = validation_.unique_keys == key_equivalence::text;
        if (text) {
            const auto valid = text_key(key);
            if (!valid) {
                return valid.error();
            }
        }
        std::size_t position = parent.value.payload;
        while (position < key.start) {
            const auto previous = read_header<Traits>(input_, position, options_, work_);
            if (!previous) {
                return previous.error();
            }
            const auto previous_end = extent(*previous, text);
            if (!previous_end) {
                return previous_end.error();
            }
            bool equal = false;
            if (text) {
                const auto compared = same_text(*previous, key);
                if (!compared) {
                    return compared.error();
                }
                equal = *compared;
            } else {
                equal = compare_keys(input_.subspan(position, *previous_end - position),
                                     input_.subspan(key.start, end - key.start),
                                     encoding_profile::general) == 0;
            }
            if (equal) {
                return invalid(key, errc::duplicate_key);
            }
            const auto value = read_header<Traits>(input_, *previous_end, options_, work_);
            if (!value) {
                return value.error();
            }
            const auto after = extent(*value);
            if (!after) {
                return after.error();
            }
            position = *after;
        }
        return {};
    }

    /** Next action for the iterative semantic walk. */
    enum class walk_state {
        visit,
        advance,
        complete,
    };

    /** Unwinds completed embedded roots and advances one enclosing container. */
    bool finish_value(std::size_t& end) {
        while (used_ != 0) {
            auto& parent = stack_[used_ - 1];
            if (parent.value.major == 2) {
                input_.pop();
                end = parent.end;
                --used_;
                --depth_;
                continue;
            }
            parent.next = end;
            if (parent.value.major == 5 && !parent.value_pending) {
                parent.value_pending = true;
            } else {
                parent.value_pending = false;
                ++parent.index;
            }
            return false;
        }
        return true;
    }

    /** Opens a validated container or projects a tag-24 byte string onto its embedded root. */
    basic_result<void, Traits> enter(header& value, std::size_t& end, bool embedded) {
        if (depth_ >= options_.max_depth.value_or(Traits::max_depth) || used_ == stack_.size()) {
            return located(failure<Traits>(errc::depth_limit, error_stage::resource,
                                           value.type_offset, value.start));
        }
        frame parent{};
        parent.value = value;
        parent.end = end;
        parent.next = value.payload;
        parent.content_end = end - (value.indefinite ? 1 : 0);
        if (embedded) {
            const auto opened = input_.push(value, options_, work_);
            if (!opened) {
                return located(opened.error());
            }
        }
        stack_[used_++] = parent;
        ++depth_;
        if (!embedded) {
            return {};
        }
        const auto root = read_header<Traits>(input_, 0, options_, work_);
        if (!root) {
            return located(root.error());
        }
        const auto root_end = extent(*root);
        if (!root_end) {
            return located(root_end.error());
        }
        if (*root_end != input_.size()) {
            return located(
                failure<Traits>(errc::trailing_data, error_stage::syntax, *root_end, *root_end));
        }
        value = *root;
        end = *root_end;
        return {};
    }

    /** Checks one newly reached value and determines whether to descend or advance. */
    basic_result<walk_state, Traits> visit_value(header& value, std::size_t& end) {
        const auto distinct = unique(value, end);
        if (!distinct) {
            return located(distinct.error());
        }
        const auto embedded = tags(value, end);
        if (!embedded) {
            return located(embedded.error());
        }
        if (is_container(value) || *embedded) {
            const auto opened = enter(value, end, *embedded);
            if (!opened) {
                return opened.error();
            }
            return *embedded ? walk_state::visit : walk_state::advance;
        }
        return finish_value(end) ? walk_state::complete : walk_state::advance;
    }

    /** Closes a complete container or locates its next child. */
    basic_result<walk_state, Traits> advance(header& value, std::size_t& end) {
        auto const& parent = stack_[used_ - 1];
        if (parent.next == parent.content_end) {
            value = parent.value;
            end = parent.end;
            --used_;
            --depth_;
            return finish_value(end) ? walk_state::complete : walk_state::advance;
        }
        const auto child = read_header<Traits>(input_, parent.next, options_, work_);
        if (!child) {
            return located(child.error());
        }
        const auto child_end = extent(*child);
        if (!child_end) {
            return located(child_end.error());
        }
        value = *child;
        end = *child_end;
        return walk_state::visit;
    }

public:
    /** Binds one optional validation pass and its inherited depth/work budget. */
    semantic_validator(bytes_view input, read_options options, validation_options validation,
                       traversal_state& work, std::size_t depth)
        : input_(input), options_(options), validation_(validation), work_(work), depth_(depth) {}

    /** Checks a structurally complete root with explicit container/embedded continuations. */
    basic_result<void, Traits> run(header value, std::size_t end) {
        auto state = walk_state::visit;
        while (state != walk_state::complete) {
            const auto next =
                state == walk_state::visit ? visit_value(value, end) : advance(value, end);
            if (!next) {
                return next.error();
            }
            if (auto const* error = input_.error()) {
                return located(*error);
            }
            state = *next;
        }
        return {};
    }
};
}  // namespace webcpp::data_formats::cbor::detail
#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_SEMANTIC_VALIDATOR_HPP
