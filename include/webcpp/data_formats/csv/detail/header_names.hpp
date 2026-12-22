// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_CSV_DETAIL_HEADER_NAMES_HPP
#define WEBCPP_DATA_FORMATS_CSV_DETAIL_HEADER_NAMES_HPP

#include <webcpp/data_formats/csv/config.hpp>

#include <webcpp/data_formats/csv/error.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <new>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace webcpp::data_formats::csv::detail {

#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
/** Detect a refusing resource before a checked iterator proxy is needed. */
inline void probe_proxy(std::pmr::memory_resource* resource) {
    // MSVC allocates this block inside noexcept vector constructors and moves.
    // A refusal here still reaches the operation's allocation error handler.
    using proxy = std::_Container_proxy;
    auto* const block = resource->allocate(sizeof(proxy), alignof(proxy));
    resource->deallocate(block, sizeof(proxy), alignof(proxy));
}

/** Probe immediately before each vector construction.
    @param resource Allocator resource.
    @return The same resource.
*/
inline std::pmr::memory_resource* checked_resource(std::pmr::memory_resource* resource) {
    probe_proxy(resource);
    return resource;
}
#endif

/** Owned, unescaped header names, filled piece by piece and checked for duplicates.

    Readers keep the names for the whole table, so they are bounded by
    `limits::max_header_bytes` and `limits::max_fields`. Both vectors grow
    geometrically, so a header of n names costs O(log n) allocations and at
    most a small multiple of its final size, even from a resource that never
    frees. The structure holds no pointer to itself and stays valid when
    moved.

    The vectors are constructed with the first name, so that a reader or an
    encoder without a header allocates nothing at all, even from a resource
    that refuses every allocation: a standard library may allocate when it
    constructs or moves a container (the MSVC STL's checked iterators
    allocate a proxy through the container's allocator, in its noexcept
    constructors as well).
*/
class header_names {
    // Where a complete name ends in the bytes, and the offset of its raw field.
    struct entry {
        std::size_t end;
        std::uint64_t offset;
    };

    // The bytes of every name and where each ends, from the first name on.
    // Implicit PMR vector assignment may allocate if the resources differ.
    struct storage {  // NOLINT(bugprone-exception-escape)
        std::pmr::vector<char> bytes;
        std::pmr::vector<entry> names;

        explicit storage(std::pmr::memory_resource* resource)
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
            : bytes(0, checked_resource(resource)), names(0, checked_resource(resource)){}
#else
            : bytes(resource), names(resource) {
        }
#endif
    };

    std::pmr::memory_resource* resource_;
    std::optional<storage> storage_;

    template <class F>
    static errc guarded(F&& f) noexcept {
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
        try {
#endif
            f();
            return errc::success;
#ifndef WEBCPP_DATA_FORMATS_CSV_NO_EXCEPTIONS
        } catch (std::bad_alloc const&) {
            return errc::allocation_failure;
        } catch (std::length_error const&) {
            return errc::allocation_failure;
        }
#endif
    }

    // The storage, constructed by the first name.
    storage& stored() {
        if (!storage_) {
            storage_.emplace(resource_);
        }
        return *storage_;
    }

    [[nodiscard]] std::size_t used() const noexcept {
        return storage_ ? storage_->bytes.size() : 0;
    }

public:
    /** Bind the resource of every allocation; nothing is allocated before the first name.
        @param resource Resource that outlives the names.
    */
    explicit header_names(std::pmr::memory_resource* resource) noexcept : resource_(resource) {}

    /** Copy names into the default resource selected by a PMR copy constructor.
        @param other Source of the names.
    */
    header_names(header_names const& other) : resource_(std::pmr::get_default_resource()) {
        if (other.storage_) {
            stored() = *other.storage_;
        }
    }

    /** Transfer the names and their resource. */
    header_names(header_names&&) noexcept = default;

    /** Copy into the current resource, even before its first use.
        @param other Names to copy.
        @return This collection.
    */
    header_names& operator=(header_names const& other) {
        if (this != &other) {
            if (other.storage_) {
                stored() = *other.storage_;
            } else {
                clear();
            }
        }
        return *this;
    }

    /** Transfer storage only across equal resources.
        @param other Names to transfer.
        @return This collection with its original resource.
    */
    // Assigning across unequal PMR resources may need new storage.
    // NOLINTNEXTLINE(bugprone-exception-escape,performance-noexcept-move-constructor)
    header_names& operator=(header_names&& other) {
        if (this != &other) {
            if (*resource_ != *other.resource_) {
                return *this = static_cast<header_names const&>(other);
            }
            if (other.storage_) {
                stored() = std::move(*other.storage_);
            } else {
                storage_.reset();
            }
        }
        return *this;
    }

    /** Release the owned names. */
    ~header_names() = default;

    /** Forget every name, keeping capacity. */
    void clear() noexcept {
        if (storage_) {
            storage_->bytes.clear();
            storage_->names.clear();
        }
    }

    /** Bytes that still fit under a limit.
        @param limit Maximum bytes of all names together.
        @return The remaining room.
    */
    [[nodiscard]] std::uint64_t room(std::uint64_t limit) const noexcept {
        return used() >= limit ? 0 : limit - used();
    }

    /** Append a piece of the current name.
        @param piece Unescaped bytes.
        @param limit Maximum bytes of all names together.
        @return header_limit_exceeded, allocation_failure or success.
    */
    errc append(std::string_view piece, std::uint64_t limit) noexcept {
        if (piece.size() > limit || used() > limit - piece.size()) {
            return errc::header_limit_exceeded;
        }
        return guarded([&] {
            auto& bytes = stored().bytes;
            bytes.insert(bytes.end(), piece.begin(), piece.end());
        });
    }

    /** Close the current name.
        @param offset Absolute offset of its raw field.
        @return allocation_failure or success.
    */
    errc finish(std::uint64_t offset) noexcept {
        return guarded([&] {
            auto& s = stored();
            s.names.push_back({.end = s.bytes.size(), .offset = offset});
        });
    }

    /** Number of complete names.
        @return The count.
    */
    [[nodiscard]] std::size_t size() const noexcept {
        return storage_ ? storage_->names.size() : 0;
    }

    /** A complete name.
        @param i Index below size().
        @return Its bytes, valid until the next change.
    */
    [[nodiscard]] std::string_view operator[](std::size_t i) const noexcept {
        // An index below size() means the storage exists.
        if (!storage_) {
            return {};
        }
        auto const begin = i == 0 ? 0 : storage_->names[i - 1].end;
        return {storage_->bytes.data() + begin, storage_->names[i].end - begin};
    }

    /** Absolute offset of the raw field of a name.
        @param i Index below size().
        @return The offset.
    */
    [[nodiscard]] std::uint64_t offset(std::size_t i) const noexcept {
        return storage_ ? storage_->names[i].offset : 0;
    }

    /** Find the first name, in input order, equal to an earlier one.

        Sorts indices once: O(n log n) comparisons for n names.
        @param ec Set to allocation_failure when the index cannot be allocated.
        @return Its index, or nothing when every name is unique.
    */
    [[nodiscard]] std::optional<std::size_t> duplicate(errc& ec) const noexcept {
        std::optional<std::size_t> found;
        ec = guarded([&] {
            if (!storage_) {
                return;
            }
#if defined(_MSC_VER) && _ITERATOR_DEBUG_LEVEL != 0
            probe_proxy(resource_);
#endif
            std::pmr::vector<std::size_t> order(size(), storage_->bytes.get_allocator());
            for (std::size_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            std::ranges::sort(order, [this](std::size_t a, std::size_t b) {
                auto const x = (*this)[a];
                auto const y = (*this)[b];
                return x != y ? x < y : a < b;
            });
            for (std::size_t i = 1; i < order.size(); ++i) {
                if ((*this)[order[i - 1]] == (*this)[order[i]] && order[i - 1] < order[i] &&
                    (!found || order[i] < *found)) {
                    found = order[i];
                }
            }
        });
        return found;
    }
};

}  // namespace webcpp::data_formats::csv::detail

#endif  // WEBCPP_DATA_FORMATS_CSV_DETAIL_HEADER_NAMES_HPP
