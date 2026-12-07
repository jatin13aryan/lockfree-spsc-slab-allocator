# Lock-Free SPSC Ring Buffer & Fixed-Block Slab Allocator

A **C++20** low-latency systems library implementing a lock-free Single-Producer Single-Consumer (SPSC) ring buffer and a cache-aligned fixed-block slab allocator with deterministic $O(1)$ operations, explicit memory-ordering contracts, and ThreadSanitizer verification.

The project avoids lock contention, dynamic heap fragmentation, and false sharing across CPU cores. It includes standalone unit/concurrency tests, core-pinned throughput and tail-latency benchmarks, and CMake/GCC build support.

**Repository:** [jatin13aryan/lockfree-spsc-slab-allocator](https://github.com/jatin13aryan/lockfree-spsc-slab-allocator)

---

## Table of Contents

- [Overview](#overview)
- [Features](#features)
- [Architecture and Memory Layout](#architecture-and-memory-layout)
- [Fixed-Block Slab Allocator](#fixed-block-slab-allocator)
- [Lock-Free SPSC Ring Buffer](#lock-free-spsc-ring-buffer)
- [Memory Ordering and Synchronization](#memory-ordering-and-synchronization)
- [Performance Benchmarks](#performance-benchmarks)
- [Project Structure](#project-structure)
- [Build and Run](#build-and-run)
- [Running Tests and Benchmarks](#running-tests-and-benchmarks)
- [Design Decisions and Limitations](#design-decisions-and-limitations)
- [Author](#author)

---

## Overview

High-throughput systems such as trading engines, telemetry pipelines, and low-latency worker queues often suffer from allocator lock contention, unpredictable heap latency, and cross-core cache-line bouncing.

This repository implements two foundational C++20 primitives:

1. **`sys::FixedSlabAllocator`** (`include/slab_allocator.hpp`): Pre-allocates a `64B`-aligned contiguous arena partitioned into fixed-stride blocks with an intrusive free-list for $O(1)$ allocation and deallocation.
2. **`sys::SpscRingBuffer`** (`include/spsc_ring_buffer.hpp`): A bounded lock-free SPSC queue using power-of-two bitmasking, cached remote indices, and `64B` cache-line alignment (`alignas(64)`).

### Technology Stack

| Component | Specification |
| :--- | :--- |
| Language Standard | C++20 (`std::atomic`, `alignas`, `std::aligned_alloc`) |
| Compiler and Build | GCC 15.2 (`-O2` / `-O3`), CMake |
| Concurrency Verification | ThreadSanitizer (`-fsanitize=thread`) |
| Benchmark Environment | Linux (WSL2 Ubuntu), core-pinned threads (`pthread_setaffinity_np`) |
| Version Control | Git and GitHub |

---

## Features

### Fixed-Block Slab Allocator

- Contiguous `64B` cache-aligned memory pool (`pool_`) with stride rounded up to a multiple of `64B`.
- Intrusive singly linked free-list (`FreeNode*`) stored directly inside free blocks with zero extra metadata overhead.
- Deterministic $O(1)$ `allocate()` and `deallocate()` operations without `malloc`/`free` or mutex locks.
- Arena ownership and stride-alignment validation via `owns(ptr)`, plus `reset()` to rebuild the free-list cleanly.

### Lock-Free SPSC Ring Buffer

- Bounded capacity enforced as a power of two at compile time (`static_assert`), using `& (Capacity - 1)` instead of modulo division.
- Cache-line isolation (`alignas(64)`) separating producer state (`head_`, `cached_tail_`), consumer state (`tail_`, `cached_head_`), and ring storage (`buffer_`).
- Acquire/release atomic synchronization paired with relaxed local snapshot checks to minimize cross-core cache invalidations.
- Non-blocking push/pop interface suitable for single-producer / single-consumer pipelines.

### Verification and Benchmarking

- Correctness and multi-threaded stress suite (`tests/test_correctness.cpp`).
- Clean execution under ThreadSanitizer (`test_tsan`) with zero data races.
- Core-pinned throughput and p99 tail-latency benchmarks (`benchmarks/bench_throughput.cpp`).

---

## Architecture and Memory Layout

The repository separates header-only core primitives, verification tests, and benchmarks.

### High-Level System Layout

```text
                C++20 Low-Latency Primitives
                             |
         +-------------------+-------------------+
         |                                       |
  Slab Allocator                        SPSC Ring Buffer
  (include/slab_allocator.hpp)          (include/spsc_ring_buffer.hpp)
         |                                       |
  +------+------+                         +------+------+
  |             |                         |             |
64B-Aligned   Intrusive O(1)          alignas(64)   Acquire / Release
Pool Arena    Free-List                 State Split   Atomics + Masking
```

### Core Components

| File | Responsibility |
| :--- | :--- |
| `include/slab_allocator.hpp` | Cache-aligned `64B`-stride slab allocator with intrusive $O(1)$ free-list, `allocate()`, `deallocate()`, `reset()`, and `owns()`. |
| `include/spsc_ring_buffer.hpp` | Lock-free power-of-two SPSC ring buffer with `alignas(64)` isolation, cached indices, and acquire/release atomics. |
| `tests/test_correctness.cpp` | Functional and multi-threaded correctness tests for the slab allocator and SPSC ring buffer. |
| `benchmarks/bench_throughput.cpp` | Core-pinned benchmarks comparing latency, throughput, and p99 tail latency against standard baselines. |
| `CMakeLists.txt` | CMake build configuration for C++20 targets. |

---

## Fixed-Block Slab Allocator

`sys::FixedSlabAllocator` allocates one contiguous `64B`-aligned arena upfront and links free slots together in place.

```text
Contiguous 64B Cache-Aligned Arena (pool_)
+------------------------+------------------------+------------------------+--------+
| Block 0 (64B stride)   | Block 1 (64B stride)   | Block 2 (64B stride)   | ...    |
| [ next_ptr ------------+-> [ next_ptr -----------+-> [ nullptr ]          |        |
+------------------------+------------------------+------------------------+--------+
  ^
  |
free_head_  --> allocate(): pop head in O(1)   |   deallocate(): push head in O(1)
```

### Allocation and Deallocation Flow

- **Initialization:** Computes stride aligned to `64B` and threads all blocks into a singly linked free-list starting at `free_head_`.
- **`allocate()`:** Pops the current `free_head_` node in $O(1)$ time and advances `free_head_` to `head->next`; returns `nullptr` when exhausted.
- **`deallocate(ptr)`:** Pushes the freed block back onto `free_head_` in $O(1)$ time so the slot is immediately reusable without coalescing or allocator locks.
- **`owns(ptr)` and `reset()`:** Checks whether `ptr` lies within `pool_` at a valid stride boundary, and `reset()` reinitializes the free-list across the arena.

---

## Lock-Free SPSC Ring Buffer

`sys::SpscRingBuffer` coordinates one producer thread and one consumer thread over a fixed power-of-two array while keeping producer and consumer metadata off shared cache lines.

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

### Cache-Line Isolation and Indexing

- **False-Sharing Prevention:** Aligning producer state (`head_`, `cached_tail_`), consumer state (`tail_`, `cached_head_`), and `buffer_` to `64B` cache lines prevents one core's writes from invalidating the other core's active index cache line.
- **Bitwise Wrap-Around:** With capacity $N = 2^k$, index advancement uses `idx = (idx + 1) & (N - 1)`, avoiding division/modulo instructions on the hot path.
- **Cached Remote Indices:** Each side keeps a local copy (`cached_tail_` for producer, `cached_head_` for consumer) so steady-state full/empty checks avoid reading the remote atomic variable on every operation.

---

## Memory Ordering and Synchronization

Correctness on weakly ordered and cache-coherent architectures relies on pairing `release` stores with `acquire` loads rather than using sequential consistency everywhere:

1. **Producer Publish (`release`):** The producer writes the element into `buffer_[head]` and then stores the updated `head_` index with `std::memory_order_release`. All prior writes in the producer become visible before or when the `acquire` load observes the new `head_`.
2. **Consumer Consume (`acquire` / `release`):** The consumer loads `head_` with `std::memory_order_acquire` before reading `buffer_[tail]`, ensuring payload visibility. After consuming the item, the consumer updates `tail_` with `std::memory_order_release` so the producer can safely reuse the slot.
3. **Local Cache Refresh (`relaxed`):** Reading or updating local/cached state (`cached_tail_`, `cached_head_`) uses `std::memory_order_relaxed` because single-owner invariants already govern those snapshots.

---

## Performance Benchmarks

Benchmarks were run on Linux (WSL2 Ubuntu, `GCC 15.2 -O3`) with producer and consumer threads pinned via `pthread_setaffinity_np` to CPU 0 and CPU 1.

### FixedSlabAllocator vs. `std::malloc` / `std::free`

| Allocator | Average Latency | Relative Speedup |
| :--- | :---: | :---: |
| `std::malloc` / `std::free` | `39.83 ns/op` | `1.00x` (baseline) |
| **`sys::FixedSlabAllocator`** | **`3.62 ns/op`** | **`10.99x` faster** |

### SPSC Ring Buffer vs. `std::queue` + `std::mutex` (10M Messages)

| Queue Implementation | Throughput | Total Time (10M msgs) | p99 Tail Latency | p99 Reduction |
| :--- | :---: | :---: | :---: | :---: |
| `std::queue` + `std::mutex` | `2.19 M ops/sec` | `4.57 s` | `3206.00 ns` | baseline |
| **`sys::SpscRingBuffer`** | **`13.11 M ops/sec`** | **`0.76 s`** | **`151.00 ns`** | **`95.29%` lower** |

---

## Project Structure

```text
lockfree-spsc-slab-allocator/
├── include/
│   ├── slab_allocator.hpp
│   └── spsc_ring_buffer.hpp
├── tests/
│   └── test_correctness.cpp
├── benchmarks/
│   └── bench_throughput.cpp
├── CMakeLists.txt
├── .gitignore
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

### Direct `g++` Build

```bash
g++ -std=c++20 -O2 -Wall -Wextra -pthread -Iinclude tests/test_correctness.cpp -o test_correctness
./test_correctness

g++ -std=c++20 -O3 -Wall -Wextra -pthread -Iinclude benchmarks/bench_throughput.cpp -o bench_throughput
./bench_throughput
```

---

## Running Tests and Benchmarks

### 1. Correctness Suite

```bash
g++ -std=c++20 -O2 -Wall -Wextra -pthread -Iinclude tests/test_correctness.cpp -o test_correctness && ./test_correctness
```

### 2. ThreadSanitizer Check

```bash
g++ -std=c++20 -O1 -g -fsanitize=thread -pthread -Iinclude tests/test_correctness.cpp -o test_tsan && ./test_tsan
```

### 3. Throughput & Tail-Latency Benchmark

```bash
g++ -std=c++20 -O3 -Wall -Wextra -pthread -Iinclude benchmarks/bench_throughput.cpp -o bench_throughput && ./bench_throughput
```

---

## Design Decisions and Limitations

This implementation focuses on clean, auditable C++20 primitives for low-latency single-producer / single-consumer and fixed-size allocation workloads.

Current scope and limitations:

- **Strict SPSC concurrency:** `SpscRingBuffer` is designed for one producer thread and one consumer thread; multiple producers or multiple consumers require an MPSC/MPMC design or external synchronization.
- **Fixed-size blocks and bounded capacity:** `FixedSlabAllocator` serves uniform block sizes from a pre-allocated arena, and `SpscRingBuffer` has a fixed compile-time capacity without dynamic resizing.
- **Per-thread / non-concurrent slab free-list:** `FixedSlabAllocator` uses a non-atomic intrusive free-list intended for single-thread or per-core ownership rather than concurrent multi-threaded allocation without synchronization.

---

## Author

**Aryan Jateen**

GitHub: [@jatin13aryan](https://github.com/jatin13aryan)

Project: [Lock-Free SPSC Ring Buffer & Fixed-Block Slab Allocator](https://github.com/jatin13aryan/lockfree-spsc-slab-allocator)
