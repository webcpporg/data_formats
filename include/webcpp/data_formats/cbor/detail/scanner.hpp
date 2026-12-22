// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_SCANNER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_SCANNER_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <webcpp/data_formats/cbor/detail/semantic_validator.hpp>

namespace webcpp::data_formats::cbor::detail {
/** Combines structural validation and independently selected semantic checks. */
template <class Traits>
class structural_scanner {
    /** Borrowed input, policies and operation-local shared accounting. */
    bytes_view input_;
    read_options options_;
    validation_options validation_;
    traversal_state& work_;
    std::size_t depth_;

public:
    /** Binds a traversal without allocating payload or index storage. */
    structural_scanner(bytes_view input, read_options options, validation_options validation,
                       traversal_state& work, std::size_t inherited_depth)
        : input_(input),
          options_(options),
          validation_(validation),
          work_(work),
          depth_(inherited_depth) {}

    /** Finishes a recognized root, charging its already-read header only once. */
    basic_result<std::size_t, Traits> run(header const& root) {
        const auto end = structure(root);
        if (!end) {
            return end.error();
        }
        if (validation_.known_tags || validation_.unique_keys != key_equivalence::none) {
            const auto checked = semantics(root, *end);
            if (!checked) {
                return checked.error();
            }
        }
        return *end;
    }

private:
    // The two passes keep their fixed stacks in separate frames, so a
    // structural skip never reserves the semantic validator's storage and an
    // unoptimized build holds one pass at a time (about 4.7 and 9.2 KiB on
    // wasm32 with the default traits).

    /** Checks the structure of a root and returns its end. */
    basic_result<std::size_t, Traits> structure(header const& root) {
        wire_scanner<Traits> wire(input_, options_, validation_, work_, depth_);
        return wire.run(root);
    }

    /** Runs the selected semantic checks over an already scanned root. */
    basic_result<void, Traits> semantics(header const& root, std::size_t end) {
        semantic_validator<Traits> validator(input_, options_, validation_, work_, depth_);
        return validator.run(root, end);
    }
};

/** Scans a root with one shared header budget and inherited structural depth. */
template <class Traits>
inline basic_result<std::size_t, Traits> scan_item(bytes_view input, std::size_t start,
                                                   read_options const& options,
                                                   traversal_state& work, std::size_t depth = 0,
                                                   validation_options validation = {}) {
    const auto root = read_header<Traits>(input, start, options, work);
    if (!root) {
        return root.error();
    }
    structural_scanner<Traits> scanner(input, options, validation, work, depth);
    return scanner.run(*root);
}
}  // namespace webcpp::data_formats::cbor::detail
#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_SCANNER_HPP
