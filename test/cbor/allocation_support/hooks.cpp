// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)
#include "hooks.hpp"
#include <cstdlib>
#include <new>

#ifdef _MSC_VER
#include <malloc.h>
#endif

namespace {
/** Counts allocations without allocating to store the counter. */
std::size_t& allocation_count() noexcept {
    static std::size_t value{};
    return value;
}
}  // namespace

void* operator new(std::size_t size) {
    ++allocation_count();
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    std::abort();
}

void* operator new[](std::size_t size) {
    return ::operator new(size);
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete[](void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t /*unused*/) noexcept {
    std::free(memory);
}

void operator delete[](void* memory, std::size_t /*unused*/) noexcept {
    std::free(memory);
}

void* operator new(std::size_t size, std::align_val_t alignment) {
    ++allocation_count();
    const auto align = static_cast<std::size_t>(alignment);
    const auto count = (size == 0 ? align : (size + align - 1) / align * align);
#ifdef _MSC_VER
    void* memory = _aligned_malloc(count, align);
#else
    void* memory = std::aligned_alloc(align, count);
#endif
    if (memory != nullptr) {
        return memory;
    }
    std::abort();
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
    return ::operator new(size, alignment);
}

void operator delete(void* memory, std::align_val_t /*unused*/) noexcept {
#ifdef _MSC_VER
    _aligned_free(memory);
#else
    std::free(memory);
#endif
}

void operator delete[](void* memory, std::align_val_t alignment) noexcept {
    ::operator delete(memory, alignment);
}

void operator delete(void* memory, std::size_t /*unused*/, std::align_val_t alignment) noexcept {
    ::operator delete(memory, alignment);
}

void operator delete[](void* memory, std::size_t /*unused*/, std::align_val_t alignment) noexcept {
    ::operator delete(memory, alignment);
}

namespace allocation_hooks {
std::size_t count() noexcept {
    return allocation_count();
}
}  // namespace allocation_hooks
