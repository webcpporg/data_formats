// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include "cases.hpp"

// Single-threaded measurement executable only. Keep instrumentation out of timing.
namespace {
struct record {
    void* raw;
    std::size_t size;
    std::size_t generation;
};

struct counter_state {
    sample::counts stats;
    bool tracking{};
    std::size_t generation{};
};

counter_state& counters() noexcept {
    // The replacement operators can run before main. Never allocate to initialize the counters.
    static constinit counter_state state{};
    return state;
}

void* allocate(std::size_t size, std::size_t alignment) {
    alignment = (std::max)(alignment, alignof(record));
    auto const extra = alignment + sizeof(record);
    if (size > SIZE_MAX - extra) {
        std::abort();
    }
    auto* const raw = std::malloc(size + extra);
    if (raw == nullptr) {
        std::abort();
    }
    auto* const first = static_cast<unsigned char*>(raw) + sizeof(record);
    auto const addr = reinterpret_cast<std::uintptr_t>(first);
    auto const aligned = (addr + alignment - 1) & ~(alignment - 1);
    auto* const p = first + (aligned - addr);
    auto& state = counters();
    ::new (p - sizeof(record)) record{
        .raw = raw,
        .size = size,
        .generation = state.tracking ? state.generation : 0,
    };
    if (state.tracking) {
        ++state.stats.calls;
        state.stats.live += size;
        state.stats.peak = (std::max)(state.stats.live, state.stats.peak);
    }
    return p;
}

void release(void* p) noexcept {
    if (p == nullptr) {
        return;
    }
    auto const* const header =
        reinterpret_cast<record const*>(static_cast<unsigned char*>(p) - sizeof(record));
    auto& state = counters();
    if (state.tracking && header->generation == state.generation) {
        if (state.stats.live < header->size) {
            std::abort();
        }
        state.stats.live -= header->size;
    }
    std::free(header->raw);
}
}  // namespace

void sample::start_count() {
    auto& state = counters();
    ++state.generation;
    state.stats = {};
    state.tracking = true;
}

void sample::retain_count() {
    auto& state = counters();
    if (state.tracking) {
        state.stats.retained = state.stats.live;
        state.stats.captured = true;
    }
}

sample::counts sample::stop_count() {
    auto& state = counters();
    state.tracking = false;
    return state.stats;
}

void* operator new(std::size_t sz) {
    return allocate(sz, alignof(std::max_align_t));
}

void* operator new[](std::size_t sz) {
    return ::operator new(sz);
}

void* operator new(std::size_t sz, std::align_val_t a) {
    return allocate(sz, static_cast<std::size_t>(a));
}

void* operator new[](std::size_t sz, std::align_val_t a) {
    return ::operator new(sz, a);
}

void operator delete(void* p) noexcept {
    release(p);
}

void operator delete[](void* p) noexcept {
    release(p);
}

void operator delete(void* p, std::size_t /*unused*/) noexcept {
    release(p);
}

void operator delete[](void* p, std::size_t /*unused*/) noexcept {
    release(p);
}

void operator delete(void* p, std::align_val_t /*unused*/) noexcept {
    release(p);
}

void operator delete[](void* p, std::align_val_t /*unused*/) noexcept {
    release(p);
}

void operator delete(void* p, std::size_t /*unused*/, std::align_val_t /*unused*/) noexcept {
    release(p);
}

void operator delete[](void* p, std::size_t /*unused*/, std::align_val_t /*unused*/) noexcept {
    release(p);
}
