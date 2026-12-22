// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// What a standard container allocates for itself through its allocator, rebound, whatever it
// holds: the MSVC STL's checked iterators (_ITERATOR_DEBUG_LEVEL above 0, the default of a debug
// build) allocate a proxy for each container when it is constructed and when it is moved, in its
// noexcept constructors as well; the other standard libraries allocate nothing so. A test that
// counts a resource's requests exactly, or remembers the largest, leaves such a block out, as the
// tests of WebCPP Codecs, Document and Trystero do: it holds no byte of what the test measures.
// Measured once, on an empty std::pmr::vector. An operation that is to allocate nothing at all is
// checked with a block_counter instead, which counts such blocks too.

#ifndef WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_BOOKKEEPING_HPP
#define WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_BOOKKEEPING_HPP

#include <cstddef>
#include <memory_resource>
#include <vector>

namespace test {

/** The block one standard container allocates for itself; its size is 0 when there is none. */
struct container_bookkeeping {
    /** The size of the block, or 0. */
    std::size_t bytes = 0;
    /** The alignment of the block, or 0. */
    std::size_t alignment = 0;
};

/** What a standard container allocates for itself on this standard library. */
inline container_bookkeeping const& bookkeeping() {
    /** A resource that records the first block asked of it. */
    class measuring final : public std::pmr::memory_resource {
    public:
        /** The first block asked for. */
        container_bookkeeping seen;

    private:
        void* do_allocate(std::size_t size, std::size_t alignment) override {
            if (seen.bytes == 0) {
                seen = container_bookkeeping{.bytes = size, .alignment = alignment};
            }
            return std::pmr::new_delete_resource()->allocate(size, alignment);
        }

        void do_deallocate(void* pointer, std::size_t size, std::size_t alignment) override {
            std::pmr::new_delete_resource()->deallocate(pointer, size, alignment);
        }

        [[nodiscard]] bool do_is_equal(
            std::pmr::memory_resource const& other) const noexcept override {
            return this == &other;
        }
    };

    static container_bookkeeping const measured = [] {
        measuring resource;
        {
            std::pmr::vector<int> const empty{&resource};
        }
        return resource.seen;
    }();
    return measured;
}

/** Whether a block of `size` bytes at `alignment` may be a standard container's own, as
    bookkeeping() measures it; never on a standard library that allocates none.
    @param size Size of the block.
    @param alignment Alignment of the block.
    @return True when the block has the size and alignment of the container's own.
*/
inline bool is_bookkeeping(std::size_t size, std::size_t alignment) {
    container_bookkeeping const& own = bookkeeping();
    return own.bytes != 0 && size == own.bytes && alignment == own.alignment;
}

/** A resource that counts every block asked of it, a standard container's own included: what an
    operation that is to allocate nothing at all must leave at zero. */
class block_counter final : public std::pmr::memory_resource {
public:
    /** The blocks asked for so far.
        @return The count.
    */
    [[nodiscard]] std::size_t blocks() const noexcept { return blocks_; }

private:
    std::size_t blocks_{};

    void* do_allocate(std::size_t size, std::size_t alignment) override {
        ++blocks_;
        return std::pmr::new_delete_resource()->allocate(size, alignment);
    }

    void do_deallocate(void* pointer, std::size_t size, std::size_t alignment) override {
        std::pmr::new_delete_resource()->deallocate(pointer, size, alignment);
    }

    [[nodiscard]] bool do_is_equal(std::pmr::memory_resource const& other) const noexcept override {
        return this == &other;
    }
};

}  // namespace test

#endif  // WEBCPP_DATA_FORMATS_MESSAGE_PACK_TEST_SUPPORT_BOOKKEEPING_HPP
