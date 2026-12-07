#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace sys {

template <size_t BlockSize, size_t BlockCount>
class FixedSlabAllocator {
    static_assert(BlockSize >= sizeof(void*), "BlockSize must hold an embedded free-list pointer");
    static_assert(BlockCount > 0, "BlockCount must be greater than zero");

    static constexpr size_t kCacheLine = 64;
    static constexpr size_t kStride =
        (BlockSize + kCacheLine - 1) & ~(kCacheLine - 1);

    struct FreeNode {
        FreeNode* next;
    };

public:
    FixedSlabAllocator() {
        const size_t total_bytes = kStride * BlockCount;
        pool_ = static_cast<uint8_t*>(std::aligned_alloc(kCacheLine, total_bytes));
        if (!pool_) {
            throw std::bad_alloc();
        }
        reset();
    }

    ~FixedSlabAllocator() {
        std::free(pool_);
    }

    FixedSlabAllocator(const FixedSlabAllocator&) = delete;
    FixedSlabAllocator& operator=(const FixedSlabAllocator&) = delete;

    void reset() noexcept {
        free_head_ = nullptr;
        allocated_ = 0;
        for (size_t i = BlockCount; i > 0; --i) {
            auto* node = reinterpret_cast<FreeNode*>(pool_ + (i - 1) * kStride);
            node->next = free_head_;
            free_head_ = node;
        }
    }

    [[nodiscard]] void* allocate() noexcept {
        if (!free_head_) [[unlikely]] {
            return nullptr;
        }
        FreeNode* node = free_head_;
        free_head_ = node->next;
        ++allocated_;
        return static_cast<void*>(node);
    }

    void deallocate(void* ptr) noexcept {
        if (!ptr) [[unlikely]] {
            return;
        }
        assert(owns(ptr) && "Pointer does not belong to this slab");
        auto* node = static_cast<FreeNode*>(ptr);
        node->next = free_head_;
        free_head_ = node;
        --allocated_;
    }

    [[nodiscard]] bool owns(const void* ptr) const noexcept {
        const auto* p = static_cast<const uint8_t*>(ptr);
        return p >= pool_ &&
               p < (pool_ + kStride * BlockCount) &&
               ((reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(pool_)) % kStride == 0);
    }

    [[nodiscard]] size_t allocated_count() const noexcept { return allocated_; }
    [[nodiscard]] static constexpr size_t capacity() noexcept { return BlockCount; }

private:
    alignas(kCacheLine) uint8_t* pool_{nullptr};
    FreeNode* free_head_{nullptr};
    size_t allocated_{0};
};

} // namespace sys
