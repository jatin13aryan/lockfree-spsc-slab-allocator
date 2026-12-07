\# Lock-Free SPSC Ring Buffer \& Fixed-Block Slab Allocator



Low-latency systems components implemented in \*\*C++20\*\* with `std::atomic` memory ordering, cache-line alignment (`alignas(64)`), and Linux `GCC -O3` build/benchmark support.



\## Components



1\. \*\*Fixed-Block Slab Allocator (`include/slab\_allocator.hpp`)\*\*

&#x20;  - Pre-allocates a cache-line-aligned pool (`64B` stride) with an embedded $O(1)$ singly linked free-list (`allocate()`, `deallocate()`, `reset()`, `owns()`).

&#x20;  - Designed for single-thread / per-thread ownership without cross-thread lock contention or heap fragmentation.



2\. \*\*Lock-Free SPSC Ring Buffer (`include/spsc\_ring\_buffer.hpp`)\*\*

&#x20;  - Bounded Single-Producer Single-Consumer queue using power-of-two capacity (`\& (Capacity - 1)` masking).

&#x20;  - Uses `std::memory\_order\_relaxed` for local index loads, `std::memory\_order\_acquire` / `std::memory\_order\_release` for cross-thread synchronization, cached `head`/`tail` indices, and `alignas(64)` padding to prevent false sharing.



\## Build \& Run (Linux / GCC)



\### CMake Release Build

```bash

cmake -B build -DCMAKE\_BUILD\_TYPE=Release

cmake --build build -j

./build/test\_correctness

./build/bench\_throughput

