// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_DETAIL_EXTENDED_JSON_INPUT_HPP
#define WEBCPP_DATA_FORMATS_BSON_DETAIL_EXTENDED_JSON_INPUT_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <webcpp/data_formats/bson/error.hpp>

#include <boost/json/basic_parser_impl.hpp>
#include <boost/json/parse_options.hpp>
#include <boost/json/value.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/result.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace webcpp::data_formats::bson::adapters::detail::extjson {

namespace json = boost::json;
/** Error code shared by the JSON callbacks and the BSON encoder. */
using code = boost::system::error_code;
/** Success or the first error encountered during a write. */
using status = boost::system::result<void>;

// Extended JSON recommends 200 levels. The encoder separately enforces
// its own BSON depth bound after resolving wrappers.
/** Maximum depth of the input tree, including type wrappers. */
inline constexpr std::size_t json_depth = 200;

// A regular Boost.JSON DOM parse replaces earlier members on duplicate
// keys. Reject duplicates here, after unescaping and before any BSON write.
/** Build the temporary JSON tree and reject repeated decoded member names. */
class input_handler {
    std::array<json::value*, json_depth> containers_{};
    std::size_t depth_{};
    json::value* field_{};
    std::string scratch_;

    struct number_token {
        bool point{};
        bool exponent{};
        bool nonzero{};
    };

    number_token number_{};

    json::value& next() {
        if (depth_ == 0) {
            return root;
        }
        if (auto* a = containers_[depth_ - 1]->if_array()) {
            return a->emplace_back(nullptr);
        }
        return *field_;
    }

    bool open(bool array, code& ec) {
        if (depth_ == json_depth) {
            ec = errc::depth_limit_exceeded;
            return false;
        }
        auto& v = next();
        if (array) {
            v.emplace_array();
        } else {
            v.emplace_object();
        }
        // A parent does not insert another member while its child is open.
        containers_[depth_++] = &v;
        return true;
    }

public:
    /** Largest element count supported by the temporary JSON array. */
    static constexpr std::size_t max_array_size = json::array::max_size();
    /** Largest member count supported by the temporary JSON object. */
    static constexpr std::size_t max_object_size = json::object::max_size();
    /** Largest decoded text value supported by the JSON storage. */
    static constexpr std::size_t max_string_size = json::string::max_size();
    /** Largest decoded member name supported by the JSON storage. */
    static constexpr std::size_t max_key_size = json::string::max_size();

    /** The parsed value, available after the document is complete. */
    json::value root;

    /** Accept the beginning of a single JSON document. */
    static bool on_document_begin(code& /*ec*/) noexcept { return true; }

    /** Accept the completed JSON document. */
    static bool on_document_end(code& /*ec*/) noexcept { return true; }

    /** Open a child array or the root array. */
    bool on_array_begin(code& ec) { return open(true, ec); }

    /** Open a child object or the root object. */
    bool on_object_begin(code& ec) { return open(false, ec); }

    /** Return to the parent of a completed array. */
    bool on_array_end(std::size_t /*size*/, code& /*ec*/) noexcept {
        --depth_;
        return true;
    }

    /** Return to the parent of a completed object. */
    bool on_object_end(std::size_t /*size*/, code& /*ec*/) noexcept {
        --depth_;
        return true;
    }

    /** Append an unescaped member name fragment to the scratch string. */
    bool on_key_part(json::string_view s, std::size_t /*size*/, code& /*ec*/) {
        scratch_.append(s.data(), s.size());
        return true;
    }

    /** Insert a unique member name and select its value slot. */
    bool on_key(json::string_view s, std::size_t n, code& ec) {
        if (!scratch_.empty()) {
            on_key_part(s, n, ec);
            s = scratch_;
        }
        auto& object = containers_[depth_ - 1]->get_object();
        auto const [pos, inserted] = object.emplace(s, nullptr);
        if (!inserted) {
            ec = errc::duplicate_key;
            return false;
        }
        field_ = &pos->value();
        scratch_.clear();
        return true;
    }

    /** Accumulate a fragment of a decoded JSON string. */
    bool on_string_part(json::string_view s, std::size_t n, code& ec) {
        return on_key_part(s, n, ec);
    }

    /** Store the completed string and release the scratch space for reuse. */
    bool on_string(json::string_view s, std::size_t n, code& ec) {
        if (!scratch_.empty()) {
            on_string_part(s, n, ec);
            s = scratch_;
        }
        next() = s;
        scratch_.clear();
        return true;
    }

    /** Track the real spelling and nonzero significand across fragments. */
    bool on_number_part(json::string_view s, code& /*ec*/) noexcept {
        if (number_.exponent) {
            return true;
        }
        for (char const c : s) {
            if (c == 'e' || c == 'E') {
                number_.exponent = true;
                break;
            }
            if (c == '.') {
                number_.point = true;
            } else if (c >= '1' && c <= '9') {
                number_.nonzero = true;
            }
        }
        return true;
    }

    /** Store an integer that fits in the BSON signed integer range. */
    bool on_int64(std::int64_t v, json::string_view /*text*/, code& /*ec*/) {
        next() = v;
        number_ = {};
        return true;
    }

    /** Reject a positive integer beyond the signed BSON range. */
    static bool on_uint64(std::uint64_t /*v*/, json::string_view /*text*/, code& ec) {
        // Boost.JSON uses unsigned integers only beyond INT64_MAX.
        ec = errc::integer_overflow;
        return false;
    }

    /** Accept finite real values and diagnose oversized integer tokens. */
    bool on_double(double v, json::string_view s, code& ec) {
        // Boost.JSON can deliver signed zero for a nonzero token below the
        // binary64 range. Only a zero result needs a significand check.
        if (v == 0.0) {
            on_number_part(s, ec);
        }
        if (!number_.point && !number_.exponent &&
            s.find_first_of(".Ee") == json::string_view::npos) {
            ec = errc::integer_overflow;
            return false;
        }
        if (!std::isfinite(v) || (v == 0.0 && number_.nonzero)) {
            ec = errc::invalid_extended_json;
            return false;
        }
        next() = v;
        number_ = {};
        return true;
    }

    /** Store a JSON Boolean in the selected slot. */
    bool on_bool(bool v, code& /*ec*/) {
        next() = v;
        return true;
    }

    /** Store a JSON null in the selected slot. */
    bool on_null(code& /*ec*/) {
        next() = nullptr;
        return true;
    }

    // The parser has comments disabled.
    /** Satisfy the parser callback contract for disabled comment fragments. */
    static bool on_comment_part(json::string_view /*text*/, code& /*ec*/) noexcept { return true; }

    /** Satisfy the parser callback contract for disabled comments. */
    static bool on_comment(json::string_view /*text*/, code& /*ec*/) noexcept { return true; }
};

/** Read exactly one root object and translate JSON failures to BSON errors. */
[[nodiscard]] inline boost::system::result<json::value> read_input(std::string_view text) {
    if (text.empty()) {
        return make_error_code(errc::invalid_extended_json);
    }
    json::parse_options options;
    options.max_depth = json_depth;
    options.numbers = json::number_precision::precise;
    json::basic_parser<input_handler> parser(options);
    code ec;
    auto const used = parser.write_some(false, text.data(), text.size(), ec);
    if (ec == json::error::too_deep) {
        return make_error_code(errc::depth_limit_exceeded);
    }
    if (ec && ec.category() == bson_category()) {
        return ec;
    }
    if (ec || used != text.size() || !parser.done()) {
        return make_error_code(errc::invalid_extended_json);
    }
    if (!parser.handler().root.is_object()) {
        return make_error_code(errc::root_not_document);
    }
    return std::move(parser.handler().root);
}

}  // namespace webcpp::data_formats::bson::adapters::detail::extjson

#endif  // WEBCPP_DATA_FORMATS_BSON_DETAIL_EXTENDED_JSON_INPUT_HPP
