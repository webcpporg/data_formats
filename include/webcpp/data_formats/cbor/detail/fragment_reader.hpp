// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CBOR_DETAIL_FRAGMENT_READER_HPP
#define WEBCPP_DATA_FORMATS_CBOR_DETAIL_FRAGMENT_READER_HPP
#include <webcpp/data_formats/cbor/config.hpp>

#include <array>
#include <webcpp/data_formats/cbor/detail/header.hpp>

namespace webcpp::data_formats::cbor::detail {
/** A bounded logical reader over nested, structurally checked byte-string payloads. */
template <class Traits>
class fragment_reader {
    /** One byte-string projection from its parent's logical coordinates. */
    struct layer {
        /** The already checked byte-string header in the parent. */
        header value{};
        /** Logical payload length and physical EOF position. */
        std::size_t length{}, eof{};
        /** Last resolved nonempty chunk, cached for sequential reads. */
        std::size_t hint_begin{}, hint_size{}, hint_payload{};
        /** Parent position immediately following the cached chunk. */
        std::size_t hint_next{};
    };

    /** Continuation for resolving one logical position through a fragmented parent. */
    struct mapping {
        /** Target layer and logical index or remaining index within pending chunks. */
        std::size_t level{}, position{};
        /** Current parent chunk header and decoded length. */
        std::size_t cursor{}, length{};
        /** Encoded argument width and bytes already consumed. */
        unsigned width{}, consumed{};
        /** Zero starts resolution; one waits for initial byte; two waits for argument. */
        unsigned phase{};
        /** Original logical index used to publish the chunk cache. */
        std::size_t original{};
    };

    /** Original immutable transport storage. */
    bytes_view input_;
    /** Explicit embedded projections, with no owned payload buffers. */
    mutable std::array<layer, Traits::max_depth> layers_{};
    /** Active projection count. */
    std::size_t count_{};
    /** Shared operation counter, bound when the first projection is entered. */
    traversal_state* work_{};
    /** The operation's unchanged examined-header limit. */
    std::uint64_t max_items_{};
    /** First mapping failure, already located in the original physical input. */
    mutable std::optional<basic_diagnostic<Traits>> error_{};

    /** Charges an actual chunk-header examination before reading it. */
    bool examine(std::size_t physical) const {
        if (work_->examined >= max_items_) {
            error_ = failure<Traits>(errc::size_limit, error_stage::resource, physical, physical);
            return false;
        }
        ++work_->examined;
        return true;
    }

    /** Starts one logical projection or pushes the chunk header that must be resolved first. */
    void start_mapping(mapping& current, std::size_t& physical, std::size_t& used,
                       std::array<mapping, Traits::max_depth + 1>& pending) const noexcept {
        if (current.level == 0) {
            physical = current.position;
            --used;
            return;
        }
        auto const& source = layers_[current.level - 1];
        if (current.position == source.length) {
            physical = source.eof;
            --used;
            return;
        }
        if (!source.value.indefinite) {
            current.position += source.value.payload;
            --current.level;
            return;
        }
        if (current.position >= source.hint_begin &&
            current.position - source.hint_begin < source.hint_size) {
            current.position = source.hint_payload + current.position - source.hint_begin;
            --current.level;
            return;
        }
        current.original = current.position;
        current.cursor = source.value.payload;
        if (source.hint_size != 0 && current.position >= source.hint_begin + source.hint_size) {
            current.position -= source.hint_begin + source.hint_size;
            current.cursor = source.hint_next;
        }
        current.phase = 1;
        pending[used++] = {current.level - 1, current.cursor};
    }

    /** Continues a projection after its current chunk length has been decoded. */
    void finish_mapping(mapping& current, std::size_t& used,
                        std::array<mapping, Traits::max_depth + 1>& pending) const noexcept {
        const auto payload = current.cursor + 1 + current.width;
        if (current.position < current.length) {
            auto& source = layers_[current.level - 1];
            source.hint_begin = current.original - current.position;
            source.hint_size = current.length;
            source.hint_payload = payload;
            source.hint_next = payload + current.length;
            current.position += payload;
            --current.level;
            current.phase = 0;
        } else {
            current.position -= current.length;
            current.cursor = payload + current.length;
            current.phase = 1;
            pending[used++] = {current.level - 1, current.cursor};
        }
    }

    /** Resolves a physical byte with an explicit continuation stack, never C++ recursion. */
    std::size_t resolve(std::size_t level, std::size_t index) const noexcept {
        if (error_) {
            return 0;
        }
        std::array<mapping, Traits::max_depth + 1> pending{};
        std::size_t used = 1;
        std::size_t physical = 0;
        pending[0].level = level;
        pending[0].position = index;
        while (used != 0) {
            auto& current = pending[used - 1];
            if (current.phase == 0) {
                start_mapping(current, physical, used, pending);
                continue;
            }
            bool complete = false;
            if (current.phase == 1) {
                if (!examine(physical)) {
                    return 0;
                }
                const auto additional = input_[physical] & 31U;
                current.width = additional < 24 ? 0U : 1U << (additional - 24U);
                current.length = additional < 24 ? additional : 0;
                current.consumed = 0;
                complete = current.width == 0;
                if (!complete) {
                    current.phase = 2;
                    pending[used++] = {current.level - 1, current.cursor + 1};
                    continue;
                }
            } else {
                current.length = (current.length << 8U) | input_[physical];
                complete = ++current.consumed == current.width;
                if (!complete) {
                    pending[used++] = {current.level - 1, current.cursor + 1 + current.consumed};
                    continue;
                }
            }
            if (complete) {
                finish_mapping(current, used, pending);
            }
        }
        return physical;
    }

public:
    /** An immutable logical slice used by the shared wire/profile engine. */
    class slice {
        /** Borrowed reader and fixed logical slice coordinates. */
        fragment_reader const* reader_;
        std::size_t offset_, size_;

    public:
        /** Binds checked slice coordinates without owning bytes. */
        slice(fragment_reader const& reader, std::size_t offset, std::size_t size)
            : reader_(&reader), offset_(offset), size_(size) {}

        /** Returns this slice's logical length. */
        [[nodiscard]] std::size_t size() const noexcept { return size_; }

        /** Exposes the projection failure to bounded byte comparisons. */
        [[nodiscard]] basic_diagnostic<Traits> const* error() const noexcept {
            return reader_->error();
        }

        /** Reads a byte at a previously checked logical index. */
        std::uint8_t operator[](std::size_t index) const noexcept {
            return (*reader_)[offset_ + index];
        }
    };

    /** Binds the original immutable buffer. */
    explicit fragment_reader(bytes_view input) : input_(input) {}

    /** Returns the current logical layer's length. */
    std::size_t size() const noexcept {
        return count_ == 0 ? input_.size() : layers_[count_ - 1].length;
    }

    /** Reads a byte from the current logical layer. */
    std::uint8_t operator[](std::size_t index) const noexcept {
        const auto position = physical(index);
        return error_ ? 0 : input_[position];
    }

    /** Exposes the first physical mapping error without further input work. */
    [[nodiscard]] basic_diagnostic<Traits> const* error() const noexcept {
        if (error_.has_value()) {
            return &*error_;
        }
        return nullptr;
    }

    /** Maps a logical byte or EOF to the original physical buffer. */
    std::size_t physical(std::size_t index) const noexcept { return resolve(count_, index); }

    /** Returns a logical slice without joining chunks. */
    slice subspan(std::size_t offset, std::size_t size) const noexcept {
        return {*this, offset, size};
    }

    /** Enters an already structurally checked byte string, charging examined chunk headers. */
    basic_result<void, Traits> push(header const& value, read_options const& options,
                                    traversal_state& work) {
        if (count_ == layers_.size()) {
            return failure<Traits>(errc::depth_limit, error_stage::resource, value.type_offset,
                                   value.start);
        }
        if (error_) {
            return *error_;
        }
        work_ = &work;
        max_items_ = options.max_items;
        layer next{};
        next.value = value;
        next.eof = physical(value.payload - 1) + 1;
        if (!value.indefinite) {
            next.length = static_cast<std::size_t>(value.argument);
            if (next.length != 0) {
                next.eof = physical(value.payload + next.length - 1) + 1;
            }
        } else {
            std::size_t position = value.payload;
            while ((*this)[position] != 0xff) {
                const auto chunk = read_wire_header<Traits>(*this, position, options, work);
                if (!chunk) {
                    return chunk.error();
                }
                const auto length = static_cast<std::size_t>(chunk->argument);
                next.length += length;
                if (length != 0) {
                    next.eof = physical(chunk->payload + length - 1) + 1;
                }
                position = chunk->payload + length;
            }
        }
        if (error_) {
            return *error_;
        }
        layers_[count_++] = next;
        return {};
    }

    /** Restores the previous layer after its one complete embedded item. */
    void pop() noexcept { --count_; }
};

/** Iterates checked string content without allocating a joined payload. */
template <class Traits, class Input>
class string_reader {
    /** Borrowed logical input and operation limits. */
    Input const& input_;
    read_options const& options_;
    traversal_state& work_;
    /** Current content interval and whether further encoded chunks follow. */
    std::size_t position_, end_;
    bool indefinite_, done_{};

public:
    /** Starts at a fully structurally checked string's payload. */
    string_reader(Input const& input, header const& value, read_options const& options,
                  traversal_state& work)
        : input_(input),
          options_(options),
          work_(work),
          position_(value.payload),
          end_(value.indefinite ? value.payload
                                : value.payload + static_cast<std::size_t>(value.argument)),
          indefinite_(value.indefinite) {}

    /** Returns the next payload byte or end, with shared chunk-header budget. */
    basic_result<std::optional<std::uint8_t>, Traits> next() {
        if (auto const* error = input_error<Traits>(input_)) {
            return *error;
        }
        if (done_) {
            return std::optional<std::uint8_t>{};
        }
        while (position_ == end_) {
            if (!indefinite_ || input_[position_] == 0xff) {
                done_ = true;
                return std::optional<std::uint8_t>{};
            }
            const auto chunk = read_wire_header<Traits>(input_, position_, options_, work_);
            if (!chunk) {
                return chunk.error();
            }
            position_ = chunk->payload;
            end_ = position_ + static_cast<std::size_t>(chunk->argument);
        }
        const auto byte = input_[position_++];
        if (auto const* error = input_error<Traits>(input_)) {
            return *error;
        }
        return std::optional<std::uint8_t>{byte};
    }
};
}  // namespace webcpp::data_formats::cbor::detail
#endif  // WEBCPP_DATA_FORMATS_CBOR_DETAIL_FRAGMENT_READER_HPP
