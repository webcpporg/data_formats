// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BSON_DETAIL_STACK_HPP
#define WEBCPP_DATA_FORMATS_BSON_DETAIL_STACK_HPP

#include <webcpp/data_formats/bson/config.hpp>

#include <boost/assert.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory_resource>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::bson::detail {

/** A stack of trivially copyable entries: inline first, then from a memory resource.

    Nesting state lives here instead of on the native stack, so the depth of
    a document never costs recursion. Growth beyond the inline capacity is
    geometric and bounded by the caller's depth limit; allocation failures
    propagate from the resource.
    @tparam T Trivially copyable entry.
    @tparam Inline Entries held without allocating.
*/
template <class T, std::size_t Inline>
class small_stack {
    static_assert(std::is_trivially_copyable_v<T>);

    // Zero-filled storage: an entry is written by push before anything reads it.
    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization)
    std::array<T, Inline> local_{};
    std::pmr::memory_resource* resource_;
    T* heap_{};
    std::size_t capacity_{Inline};
    std::size_t size_{};

    T* data() noexcept { return heap_ ? heap_ : local_.data(); }

    [[nodiscard]] T const* data() const noexcept { return heap_ ? heap_ : local_.data(); }

    void release() noexcept {
        if (heap_) {
            resource_->deallocate(heap_, capacity_ * sizeof(T), alignof(T));
        }
        heap_ = nullptr;
        capacity_ = Inline;
    }

public:
    /** Use a resource for growth beyond the inline entries.
        @param resource Non-null resource that outlives the stack.
    */
    explicit small_stack(std::pmr::memory_resource* resource) noexcept : resource_(resource) {}

    /** A stack owns its storage and is not copyable. */
    small_stack(small_stack const&) = delete;
    /** A stack owns its storage and is not assignable. */
    small_stack& operator=(small_stack const&) = delete;

    /** Take the entries and any storage of another stack. */
    small_stack(small_stack&& other) noexcept
        : local_(other.local_),
          resource_(other.resource_),
          heap_(std::exchange(other.heap_, nullptr)),
          capacity_(std::exchange(other.capacity_, Inline)),
          size_(std::exchange(other.size_, 0)) {}

    /** A stack owns its storage and is not assignable. */
    small_stack& operator=(small_stack&&) = delete;

    /** Return any storage to the resource. */
    ~small_stack() { release(); }

    /** Append an entry, growing up to limit entries.
        @param value Entry.
        @param limit Largest permitted size; the caller checks it first.
    */
    void push(T const& value, std::size_t limit) {
        BOOST_ASSERT(size_ < limit);
        if (size_ == capacity_) {
            auto const grown = (std::min)((std::max)(capacity_ * 2, Inline), limit);
            auto* fresh = static_cast<T*>(resource_->allocate(grown * sizeof(T), alignof(T)));
            std::memcpy(static_cast<void*>(fresh), data(), size_ * sizeof(T));
            release();
            heap_ = fresh;
            capacity_ = grown;
        }
        data()[size_++] = value;
    }

    /** Remove and return the top entry. */
    T pop() noexcept {
        BOOST_ASSERT(size_ != 0);
        return data()[--size_];
    }

    /** The top entry. */
    [[nodiscard]] T& top() noexcept { return data()[size_ - 1]; }

    /** The top entry. */
    [[nodiscard]] T const& top() const noexcept { return data()[size_ - 1]; }

    /** The entry at a position from the bottom. */
    [[nodiscard]] T const& operator[](std::size_t i) const noexcept { return data()[i]; }

    /** The entry at a position from the bottom. */
    [[nodiscard]] T& operator[](std::size_t i) noexcept { return data()[i]; }

    /** Number of entries. */
    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    /** Whether the stack is empty. */
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    /** Remove every entry and keep the storage. */
    void clear() noexcept { size_ = 0; }
};

}  // namespace webcpp::data_formats::bson::detail

#endif  // WEBCPP_DATA_FORMATS_BSON_DETAIL_STACK_HPP
