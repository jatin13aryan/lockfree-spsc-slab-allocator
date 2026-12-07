# Lock-Free SPSC Ring Buffer & Fixed-Block Slab Allocator

[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/20)
[![Build](https://img.shields.io/badge/Build-CMake%20%7C%20GCC%2015%20-O3-2ea44f)](#build-and-run)
[![Sanitizer](https://img.shields.io/badge/Sanitizer-ThreadSanitizer%20Clean-brightgreen)](#build-and-run)

Low-latency **C++20** systems components engineered for deterministic memory allocation and lock-free Single-Producer Single-Consumer (SPSC) message passing without kernel mutex contention, dynamic heap fragmentation, or false sharing.

---

## Architecture & Memory Layout

### 1. Fixed-Block Slab Allocator (`include/slab_allocator.hpp`)

Pre-allocates a contiguous `64B`-aligned memory arena (`std::aligned_alloc`) partitioned into fixed-stride blocks. Free blocks embed an intrusive `FreeNode*` pointer directly inside unallocated payload memory, delivering **$O(1)$ deterministic `allocate()` and `deallocate()`** with zero side-band metadata overhead.

```text
Contiguous 64B Cache-Aligned Slab Arena (pool_)
+------------------------+------------------------+------------------------+--------+
| Block 0 (64B stride)   | Block 1 (64B stride)   | Block 2 (64B stride)   | ...    |
| [ next_ptr ------------+-> [ next_ptr -----------+-> [ nullptr ]          |        |
+------------------------+------------------------+------------------------+--------+
  ^
  |
free_head_  --> allocate(): pop head in O(1)   |   deallocate(): push head in O(1)
```

* **64-Byte Cache-Line Stride:** Rounds block stride up to a multiple of `64B` so adjacent blocks avoid sharing a cache line under independent access.
* **Bounds & Alignment Check:** `owns(ptr)` validates arena range and stride alignment (`offset % kStride == 0`).
* **Deterministic Ownership:** Built for single-thread or per-core ownership (`allocate()`, `deallocate()`, `reset()`, `owns()`) with zero heap fragmentation or lock overhead.

---

### 2. Lock-Free SPSC Ring Buffer (`include/spsc_ring_buffer.hpp`)

A bounded Single-Producer Single-Consumer queue backed by a compile-time power-of-two ring buffer (`std::array<T, Capacity>`). Producer and consumer fields are placed on separate `64B` cache lines (`alignas(64)`) to prevent false sharing across CPU cores.

```text
          Cache-Line Isolated State (alignas(64) per field/group)
+-------------------------------------+-------------------------------------+
| Producer Core                       | Consumer Core                       |
|  * head_        (atomic, release)   |  * tail_        (atomic, release)   |
|  * cached_tail_ (local snapshot)    |  * cached_head_ (local snapshot)    |
+------------------+------------------+------------------+------------------+
                   | writes slot[head]                   | reads slot[tail]
                   v                                       v
+--------+--------+--------+--------+--------+--------+--------+--------+
| Slot 0 | Slot 1 | Slot 2 | Slot 3 | Slot 4 | Slot 5 | Slot 6 | Slot 7 |
+--------+--------+--------+--------+--------+--------+--------+--------+
                            ^                         ^
                          tail_                     head_
                  (consumer advances)         (producer advances)
```

* **Memory Ordering Contract:**
  * Producer writes payload data first, then publishes `head_` with `std::memory_order_release`.
  * Consumer acquires `head_` with `std::memory_order_acquire`, reads the published slot safely, and advances `tail_` with `std::memory_order_release`.
  * Local index snapshots (`cached_tail_`, `cached_head_`) use `std::memory_order_relaxed` and only refresh the remote atomic counter when the local view indicates full or empty, cutting cross-core coherency traffic.
* **Power-of-Two Bitwise Masking:** Enforces power-of-two capacity at compile time (`static_assert`) and wraps indices via `& (Capacity - 1)` instead of modulo division.

---

## Performance Benchmarks

Measured on Linux (WSL2 Ubuntu, `GCC 15.2 -O3`, threads pinned via `pthread_setaffinity_np` to CPU 0 and CPU 1).

### FixedSlabAllocator vs. `std::malloc` / `std::free` (10M ops, 64B blocks)

| Allocator | Average Latency | Relative Speedup |
| :--- | :---: | :---: |
| `std::malloc` / `std::free` | `39.83 ns/op` | `1.00x` (baseline) |
| **`sys::FixedSlabAllocator`** | **`3.62 ns/op`** | **`10.99x` faster** |

### SPSC Ring Buffer vs. `std::queue` + `std::mutex` (10M messages, 65,536 capacity)

| Queue Implementation | Throughput | Total Time (10M msgs) | p99 Tail Latency | p99 Reduction |
| :--- | :---: | :---: | :---: | :---: |
| `std::queue` + `std::mutex` | `2.19 M ops/sec` | `4.57 s` | `3206.00 ns` | baseline |
| **`sys::SpscRingBuffer`** | **`13.11 M ops/sec`** | **`0.76 s`** | **`151.00 ns`** | **`95.29%` lower** |

---

## Project Layout

```text
lockfree-spsc-slab-allocator/
├── include/
│   ├── slab_allocator.hpp      # Cache-aligned O(1) fixed-block slab allocator
│   └── spsc_ring_buffer.hpp    # Lock-free C++20 SPSC ring buffer
├── tests/
│   └── test_correctness.cpp    # Functional & multi-threaded correctness tests
├── benchmarks/
│   └── bench_throughput.cpp    # Throughput & p99 tail-latency benchmarks
├── CMakeLists.txt              # CMake C++20 build target definitions
└── README.md
```

---

## Build and Run

### CMake Release Build

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/test_correctness
./build/bench_throughput
```

### Direct `g++` Build & Verification

```bash
g++ -std=c++20 -O2 -Wall -Wextra -pthread -Iinclude tests/test_correctness.cpp -o test_correctness && ./test_correctness
g++ -std=c++20 -O1 -g -fsanitize=thread -pthread -Iinclude tests/test_correctness.cpp -o test_tsan && ./test_tsan
g++ -std=c++20 -O3 -Wall -Wextra -pthread -Iinclude benchmarks/bench_throughput.cpp -o bench_throughput && ./bench_throughput
```
