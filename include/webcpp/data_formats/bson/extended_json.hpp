// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_EXTENDED_JSON_HPP
#define WEBCPP_DATA_FORMATS_BSON_EXTENDED_JSON_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/codecs/base64.hpp>
#include <webcpp/codecs/hex.hpp>
#include <webcpp/data_formats/bson/decimal128_text.hpp>
#include <webcpp/data_formats/bson/detail/extended_json_input.hpp>
#include <webcpp/data_formats/bson/detail/extended_json_scalars.hpp>
#include <webcpp/data_formats/bson/detail/stack.hpp>
#include <webcpp/data_formats/bson/encoder.hpp>
#include <webcpp/data_formats/bson/error.hpp>
#include <webcpp/data_formats/bson/types.hpp>

#include <boost/json/value.hpp>
#include <boost/system/result.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::bson {

/** A borrowed document in MongoDB Extended JSON v2. */
struct extended_json {
    /** Complete UTF-8 text kept alive until the write returns. */
    std::string_view text;
};

namespace adapters {
namespace detail::extjson {

/** Return the error for a malformed type wrapper. */
[[nodiscard]] inline status invalid() noexcept {
    return make_error_code(errc::invalid_extended_json);
}

/** Recognize a reserved Extended JSON type wrapper key. */
[[nodiscard]] inline bool wrapper(std::string_view name) noexcept {
    constexpr auto names = std::to_array<std::string_view>({
        "$numberInt",
        "$numberLong",
        "$numberDouble",
        "$numberDecimal",
        "$oid",
        "$binary",
        "$uuid",
        "$date",
        "$timestamp",
        "$regularExpression",
        "$code",
        "$scope",
        "$symbol",
        "$dbPointer",
        "$minKey",
        "$maxKey",
        "$undefined",
    });
    return name.starts_with('$') && std::ranges::find(names, name) != names.end();
}

/** Walk the temporary tree and emit BSON operations without recursive descent. */
template <class Sink>
class writer {
    struct frame {
        json::value* value{};
        std::size_t next{};
        bool scope{};
    };

    encoder<Sink>& out_;
    bson::detail::small_stack<frame, 16> stack_{std::pmr::get_default_resource()};

    status document(json::value& v, bool scope = false) {
        if (auto const r = out_.begin_document(); !r) {
            return r;
        }
        stack_.push({&v, 0, scope}, json_depth);
        return {};
    }

    status binary(json::object& o) {
        auto* encoded = o.if_contains("base64");
        auto const type = text_field(o, "subType");
        if (encoded == nullptr || !encoded->is_string() || !type || type->empty() ||
            type->size() > 2) {
            return invalid();
        }
        // Extended JSON permits either one or two hexadecimal digits.
        std::array<char, 2> const digits{type->size() == 1 ? '0' : type->front(), type->back()};
        auto const subtype =
            codecs::decode<std::array<std::uint8_t, 1>>(codecs::formats::hex, digits);
        if (!subtype) {
            return invalid();
        }
        // The temporary tree belongs to this write. Codecs supports
        // decoding base64 into its own storage, avoiding a second payload.
        auto& data = encoded->get_string();
        std::span const buffer(reinterpret_cast<std::uint8_t*>(data.data()), data.size());
        auto const n = codecs::decode(codecs::formats::base64,
                                      std::string_view(data.data(), data.size()), buffer);
        if (!n) {
            return invalid();
        }
        return out_.binary(std::as_bytes(buffer.first(*n)), subtype->front());
    }

    status pointer(json::object const& o) {
        auto const ref = text_field(o, "$ref");
        auto const* id = o.if_contains("$id");
        if (!ref || id == nullptr || !id->is_object() || id->get_object().size() != 1) {
            return invalid();
        }
        auto const text = text_field(id->get_object(), "$oid");
        if (text) {
            if (auto const parsed = oid(*text)) {
                return out_.db_pointer(*ref, *parsed);
            }
        }
        return invalid();
    }

    status expression(json::object const& o) {
        auto const pattern = text_field(o, "pattern");
        auto const options = text_field(o, "options");
        if (!pattern || !options ||
            options->find_first_not_of("ilmsux") != std::string_view::npos) {
            return invalid();
        }
        std::string sorted(*options);
        std::ranges::sort(sorted);
        return out_.regex(*pattern, sorted);
    }

    status pair(std::string_view name, json::object& o) {
        if (o.size() != 2) {
            return invalid();
        }
        if (name == "$binary") {
            return binary(o);
        }
        if (name == "$dbPointer") {
            return pointer(o);
        }
        if (name == "$regularExpression") {
            return expression(o);
        }
        if (name == "$timestamp") {
            auto const seconds = timestamp_part(o, "t");
            auto const increment = timestamp_part(o, "i");
            if (seconds && increment) {
                return out_.timestamp({.increment = *increment, .seconds = *seconds});
            }
        }
        return invalid();
    }

    status numeric(std::string_view name, std::string_view s) {
        if (name == "$numberInt") {
            if (auto const v = number<std::int32_t>(s)) {
                return out_.int32(*v);
            }
        } else if (name == "$numberLong") {
            if (auto const v = number<std::int64_t>(s)) {
                return out_.int64(*v);
            }
        } else if (name == "$numberDouble") {
            if (auto const v = real(s)) {
                return out_.float64(*v);
            }
        } else if (name == "$numberDecimal") {
            auto const v = parse_decimal128(s);
            if (!v) {
                return v.error();
            }
            return out_.decimal128(*v);
        }
        return invalid();
    }

    status text(std::string_view name, std::string_view s) {
        if (name == "$oid") {
            if (auto const id = oid(s)) {
                return out_.object_id(*id);
            }
        } else if (name == "$uuid") {
            if (auto const raw = uuid(s)) {
                return out_.binary(std::as_bytes(std::span(*raw)), binary_subtype::uuid);
            }
        } else if (name == "$symbol") {
            return out_.symbol(s);
        } else if (name == "$code") {
            return out_.javascript(s);
        } else {
            return numeric(name, s);
        }
        return invalid();
    }

    status wrapped(std::string_view name, json::value& v) {
        if (name == "$date") {
            if (auto const parsed = date(v)) {
                return out_.datetime(*parsed);
            }
        } else if (name == "$minKey" || name == "$maxKey") {
            if (v.is_int64() && v.get_int64() == 1) {
                return name == "$minKey" ? out_.min_key() : out_.max_key();
            }
        } else if (name == "$undefined") {
            if (v.is_bool() && v.get_bool()) {
                return out_.undefined();
            }
        } else if (auto* o = v.if_object()) {
            return pair(name, *o);
        } else if (auto const* s = v.if_string()) {
            return text(name, {s->data(), s->size()});
        }
        return invalid();
    }

    status object(json::value& v) {
        auto& o = v.get_object();
        if (o.size() == 2 && o.contains("$code") && o.contains("$scope")) {
            auto const source = text_field(o, "$code");
            auto* scope = o.if_contains("$scope");
            if (!source || !scope->is_object()) {
                return invalid();
            }
            if (auto const r = out_.begin_code_with_scope(*source); !r) {
                return r;
            }
            return document(*scope, true);
        }
        for (auto& field : o) {
            if (wrapper(field.key())) {
                return o.size() == 1 ? wrapped(field.key(), field.value()) : invalid();
            }
        }
        return document(v);
    }

    status element(json::value& v) {
        if (v.is_object()) {
            return object(v);
        }
        if (v.is_array()) {
            if (auto const r = out_.begin_array(); !r) {
                return r;
            }
            stack_.push({&v, 0, false}, json_depth);
            return {};
        }
        if (auto const* s = v.if_string()) {
            return out_.string({s->data(), s->size()});
        }
        if (auto const* n = v.if_int64()) {
            return std::in_range<std::int32_t>(*n) ? out_.int32(static_cast<std::int32_t>(*n))
                                                   : out_.int64(*n);
        }
        if (v.is_double()) {
            return out_.float64(v.get_double());
        }
        if (v.is_bool()) {
            return out_.boolean(v.get_bool());
        }
        return v.is_null() ? out_.null() : invalid();
    }

    status step() {
        auto& f = stack_.top();
        if (auto* a = f.value->if_array()) {
            if (f.next < a->size()) {
                return element((*a)[f.next++]);
            }
            stack_.pop();
            return out_.end_array();
        }
        auto& o = f.value->get_object();
        if (f.next < o.size()) {
            auto& field = o.begin()[f.next++];
            if (auto const r = out_.key(field.key()); !r) {
                return r;
            }
            return element(field.value());
        }
        bool const scope = f.scope;
        stack_.pop();
        auto const r = out_.end_document();
        return r && scope ? out_.end_code_with_scope() : r;
    }

public:
    /** Bind the traversal to an existing BSON encoder. */
    explicit writer(encoder<Sink>& out) : out_(out) {}

    /** Emit one root document and confirm encoder completion. */
    status run(json::value& root) {
        if (auto const r = document(root); !r) {
            return r;
        }
        while (!stack_.empty()) {
            if (auto const r = step(); !r) {
                return r;
            }
        }
        return out_.finish();
    }
};

}  // namespace detail::extjson

/** Send an Extended JSON document to a BSON encoder.

    Boost.JSON parses the entire input into a temporary tree before the first
    write. Names must be unique. JSON nesting is bounded at 200 containers,
    including wrapper objects. The encoder applies the BSON output budgets.
    On failure discard any partial output and reset the encoder before reuse.
    @tparam Sink A seekable BSON sink.
    @param out Encoder positioned before a root document.
    @param input A complete Extended JSON v2 document.
    @return Success or the first input, wrapper or encoder error.
*/
template <class Sink>
[[nodiscard]] boost::system::result<void> write(encoder<Sink>& out, extended_json input) {
    if (auto const ec = out.error()) {
        return ec;
    }
    auto root = detail::extjson::read_input(input.text);
    if (!root) {
        return root.error();
    }
    return detail::extjson::writer<Sink>(out).run(*root);
}

}  // namespace adapters
}  // namespace webcpp::data_formats::bson

#endif  // WEBCPP_DATA_FORMATS_BSON_EXTENDED_JSON_HPP
