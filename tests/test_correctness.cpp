#include "slab_allocator.hpp"
#include "spsc_ring_buffer.hpp"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

namespace {

void test_slab_allocator() {
    sys::FixedSlabAllocator<64, 16> slab;
    assert(slab.capacity() == 16);
    assert(slab.allocated_count() == 0);

    std::vector<void*> ptrs;
    ptrs.reserve(16);
    for (size_t i = 0; i < 16; ++i) {
        void* p = slab.allocate();
        assert(p != nullptr);
        assert(slab.owns(p));
        assert((reinterpret_cast<uintptr_t>(p) % 64) == 0);
        ptrs.push_back(p);
    }
    assert(slab.allocated_count() == 16);
    assert(slab.allocate() == nullptr);

    slab.deallocate(ptrs[5]);
    slab.deallocate(ptrs[10]);
    assert(slab.allocated_count() == 14);

    void* r1 = slab.allocate();
    void* r2 = slab.allocate();
    assert(r1 == ptrs[10] || r1 == ptrs[5]);
    assert(r2 == ptrs[10] || r2 == ptrs[5]);
    assert(r1 != r2);
    assert(slab.allocated_count() == 16);

    slab.reset();
    assert(slab.allocated_count() == 0);
    void* after_reset = slab.allocate();
    assert(after_reset == ptrs[0]);
    slab.deallocate(after_reset);
}

void test_spsc_ring_buffer() {
    constexpr size_t kMessages = 200000;
    sys::SpscRingBuffer<uint64_t, 1024> ring;

    std::thread producer([&] {
        for (uint64_t seq = 1; seq <= kMessages; ++seq) {
            while (!ring.push(seq)) {
                std::this_thread::yield();
            }
        }
    });

    uint64_t expected = 1;
    std::thread consumer([&] {
        uint64_t val = 0;
        while (expected <= kMessages) {
            if (ring.pop(val)) {
                assert(val == expected);
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();
    assert(expected == kMessages + 1);
}

} // namespace

int main() {
    test_slab_allocator();
    test_spsc_ring_buffer();
    std::cout << "All correctness tests passed.\n";
    return 0;
}
