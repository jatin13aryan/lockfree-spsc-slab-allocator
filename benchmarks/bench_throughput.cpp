#include "slab_allocator.hpp"
#include "spsc_ring_buffer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace {

void pin_thread_to_core(int cpu_id) {
#if defined(__linux__)
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(cpu_id, &cpuset);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
#else
    (void)cpu_id;
#endif
}

double percentile_ns(std::vector<double>& samples_ns, double p) {
    if (samples_ns.empty()) return 0.0;
    std::sort(samples_ns.begin(), samples_ns.end());
    const size_t idx = static_cast<size_t>(p * static_cast<double>(samples_ns.size() - 1));
    return samples_ns[idx];
}

void bench_slab_vs_malloc() {
    constexpr size_t kIterations = 10'000'000;
    constexpr size_t kBlockSize = 64;
    constexpr size_t kPoolSize = 1024;

    sys::FixedSlabAllocator<kBlockSize, kPoolSize> slab;
    std::vector<void*> batch(64, nullptr);

    auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < kIterations; i += batch.size()) {
        for (size_t j = 0; j < batch.size(); ++j) {
            batch[j] = slab.allocate();
        }
        for (size_t j = 0; j < batch.size(); ++j) {
            slab.deallocate(batch[j]);
        }
    }
    auto t1 = std::chrono::steady_clock::now();
    const double slab_ns =
        std::chrono::duration<double, std::nano>(t1 - t0).count() /
        static_cast<double>(kIterations);

    auto m0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < kIterations; i += batch.size()) {
        for (size_t j = 0; j < batch.size(); ++j) {
            batch[j] = std::malloc(kBlockSize);
        }
        for (size_t j = 0; j < batch.size(); ++j) {
            std::free(batch[j]);
        }
    }
    auto m1 = std::chrono::steady_clock::now();
    const double malloc_ns =
        std::chrono::duration<double, std::nano>(m1 - m0).count() /
        static_cast<double>(kIterations);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "[Slab vs malloc/free]\n"
              << "  FixedSlabAllocator avg latency : " << slab_ns << " ns/op\n"
              << "  std::malloc/free avg latency : " << malloc_ns << " ns/op\n"
              << "  Speedup                        : " << (malloc_ns / slab_ns) << "x\n\n";
}

void bench_spsc_vs_mutex_queue() {
    constexpr uint64_t kMessages = 10'000'000;
    constexpr size_t kSampleStride = 1000;

    // 1. Lock-free SPSC Ring Buffer
    sys::SpscRingBuffer<uint64_t, 65536> spsc;
    std::vector<double> spsc_latencies_ns;
    spsc_latencies_ns.reserve(kMessages / kSampleStride);

    auto s0 = std::chrono::steady_clock::now();
    std::thread prod([&] {
        pin_thread_to_core(0);
        for (uint64_t seq = 1; seq <= kMessages; ++seq) {
            auto item_start = std::chrono::steady_clock::now();
            while (!spsc.push(seq)) {
            }
            if ((seq % kSampleStride) == 0) {
                auto item_end = std::chrono::steady_clock::now();
                spsc_latencies_ns.push_back(
                    std::chrono::duration<double, std::nano>(item_end - item_start).count());
            }
        }
    });

    std::thread cons([&] {
        pin_thread_to_core(1);
        uint64_t val = 0;
        uint64_t received = 0;
        while (received < kMessages) {
            if (spsc.pop(val)) {
                ++received;
            }
        }
    });

    prod.join();
    cons.join();
    auto s1 = std::chrono::steady_clock::now();

    const double spsc_sec = std::chrono::duration<double>(s1 - s0).count();
    const double spsc_mops = (static_cast<double>(kMessages) / spsc_sec) / 1e6;
    const double spsc_p99 = percentile_ns(spsc_latencies_ns, 0.99);

    // 2. std::queue + std::mutex baseline
    std::queue<uint64_t> mtx_queue;
    std::mutex mtx;
    std::vector<double> mtx_latencies_ns;
    mtx_latencies_ns.reserve(kMessages / kSampleStride);

    auto q0 = std::chrono::steady_clock::now();
    std::thread m_prod([&] {
        pin_thread_to_core(0);
        for (uint64_t seq = 1; seq <= kMessages; ++seq) {
            auto item_start = std::chrono::steady_clock::now();
            while (true) {
                std::lock_guard<std::mutex> lk(mtx);
                if (mtx_queue.size() < 65536) {
                    mtx_queue.push(seq);
                    break;
                }
            }
            if ((seq % kSampleStride) == 0) {
                auto item_end = std::chrono::steady_clock::now();
                mtx_latencies_ns.push_back(
                    std::chrono::duration<double, std::nano>(item_end - item_start).count());
            }
        }
    });

    std::thread m_cons([&] {
        pin_thread_to_core(1);
        uint64_t received = 0;
        while (received < kMessages) {
            std::lock_guard<std::mutex> lk(mtx);
            if (!mtx_queue.empty()) {
                mtx_queue.pop();
                ++received;
            }
        }
    });

    m_prod.join();
    m_cons.join();
    auto q1 = std::chrono::steady_clock::now();

    const double mtx_sec = std::chrono::duration<double>(q1 - q0).count();
    const double mtx_mops = (static_cast<double>(kMessages) / mtx_sec) / 1e6;
    const double mtx_p99 = percentile_ns(mtx_latencies_ns, 0.99);

    const double p99_reduction_pct = ((mtx_p99 - spsc_p99) / mtx_p99) * 100.0;

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "[SPSC Ring Buffer vs std::queue + std::mutex (10M msgs)]\n"
              << "  SPSC throughput      : " << spsc_mops << " M ops/sec (" << spsc_sec << " s)\n"
              << "  Mutex queue throughput: " << mtx_mops << " M ops/sec (" << mtx_sec << " s)\n"
              << "  SPSC p99 latency     : " << spsc_p99 << " ns\n"
              << "  Mutex p99 latency    : " << mtx_p99 << " ns\n"
              << "  p99 tail reduction   : " << p99_reduction_pct << "%\n";
}

} // namespace

int main() {
    bench_slab_vs_malloc();
    bench_spsc_vs_mutex_queue();
    return 0;
}