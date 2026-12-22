// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// What a standard container allocates for itself through its allocator, rebound, whatever it
// holds: the checked iterators of the MSVC STL (_ITERATOR_DEBUG_LEVEL above 0, the default of a
// debug build) allocate a proxy for each container when it is constructed and when it is moved,
// in its noexcept constructors as well; the other standard libraries allocate nothing so. A test
// that counts a resource's requests exactly, or their sizes, leaves such a block out, as the tests
// of WebCPP Codecs, Document and Trystero do: it holds no record and no key. Measured once, on an
// empty std::pmr::vector. The proxy holds two pointers, and no block of the library matches it:
// index records come in multiples of 12, 20 or 40 bytes (20 on 32-bit targets) and saved keys
// have an alignment of 1.

#ifndef WEBCPP_DATA_FORMATS_BENCODE_TEST_BOOKKEEPING_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_TEST_BOOKKEEPING_HPP

#include <cstddef>
#include <memory_resource>
#include <vector>

namespace webcpp::data_formats::bencode::test {

/** The block one standard container allocates for itself; its size is 0 when there is none. */
struct container_bookkeeping {
    /** The size of the block, or 0. */
    std::size_t bytes = 0;
    /** The alignment of the block, or 0. */
    std::size_t alignment = 0;
};

/** What a standard container allocates for itself on this standard library.
    @return The size and alignment of the block, both 0 when there is none.
*/
inline container_bookkeeping const& bookkeeping() {
    /** A resource that records the first block asked of it. */
    class measuring final : public std::pmr::memory_resource {
    public:
        /** The first block asked for. */
        container_bookkeeping first;

    private:
        void* do_allocate(std::size_t bytes, std::size_t alignment) override {
            if (first.bytes == 0) {
                first = container_bookkeeping{.bytes = bytes, .alignment = alignment};
            }
            return std::pmr::new_delete_resource()->allocate(bytes, alignment);
        }

        void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override {
            std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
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
        return resource.first;
    }();
    return measured;
}

/** Whether a block may be a standard container's own, as bookkeeping() measures it.
    @param bytes Size of the block.
    @param alignment Alignment of the block.
    @return False on a standard library that allocates no such block.
*/
inline bool is_bookkeeping(std::size_t bytes, std::size_t alignment) {
    container_bookkeeping const& own = bookkeeping();
    return own.bytes != 0 && bytes == own.bytes && alignment == own.alignment;
}

}  // namespace webcpp::data_formats::bencode::test

#endif  // WEBCPP_DATA_FORMATS_BENCODE_TEST_BOOKKEEPING_HPP
