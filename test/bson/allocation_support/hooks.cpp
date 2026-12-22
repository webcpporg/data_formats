// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// The global allocation functions, replaced for the allocation test: each
// allocation is counted, and storage comes from malloc, or for the aligned
// forms from allocate_aligned, as Bencode's allocation test does: Windows has
// no std::aligned_alloc, so there _aligned_malloc serves them and
// _aligned_free releases them.

#include "hooks.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace {

/** The allocation count, kept without allocating. */
std::size_t& allocation_count() noexcept {
    static std::size_t value{};
    return value;
}

/** Storage of n bytes aligned to a power of two, or null. */
void* allocate_aligned(std::size_t n, std::size_t alignment) noexcept {
    alignment = (std::max)(alignment, alignof(void*));
#ifdef _WIN32
    return _aligned_malloc((n != 0u) ? n : 1, alignment);
#else
    if (n > std::numeric_limits<std::size_t>::max() - (alignment - 1)) {
        return nullptr;
    }
    auto const rounded = (n + alignment - 1) / alignment * alignment;
    return std::aligned_alloc(alignment, (rounded != 0u) ? rounded : alignment);
#endif
}

/** Release storage of allocate_aligned. */
void free_aligned(void* p) noexcept {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}

/** Count one allocation of n bytes, aligned when alignment is not 0. */
void* allocate(std::size_t n, std::size_t alignment = 0) {
    ++allocation_count();
    void* const p =
        (alignment == 0) ? std::malloc((n != 0u) ? n : 1) : allocate_aligned(n, alignment);
    if (p == nullptr) {
        std::abort();
    }
    return p;
}

}  // namespace

void* operator new(std::size_t n) {
    return allocate(n);
}

void* operator new[](std::size_t n) {
    return allocate(n);
}

void* operator new(std::size_t n, std::align_val_t a) {
    return allocate(n, static_cast<std::size_t>(a));
}

void* operator new[](std::size_t n, std::align_val_t a) {
    return allocate(n, static_cast<std::size_t>(a));
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete[](void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t /*unused*/) noexcept {
    std::free(p);
}

void operator delete[](void* p, std::size_t /*unused*/) noexcept {
    std::free(p);
}

void operator delete(void* p, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

void operator delete[](void* p, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

void operator delete(void* p, std::size_t /*unused*/, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

void operator delete[](void* p, std::size_t /*unused*/, std::align_val_t /*unused*/) noexcept {
    free_aligned(p);
}

namespace allocation_hooks {

std::size_t count() noexcept {
    return allocation_count();
}

}  // namespace allocation_hooks
