// Producer thread pushes 0..N-1 into the queue, consumer thread (the
// "matching thread") pops them and checks strict ordering + completeness.
// This is the concurrency property the engine actually depends on: a
// single producer and single consumer must never observe torn or
// reordered items even with no locks in the hot path.
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>
#include "spsc_queue.hpp"

int main() {
    constexpr int N = 2'000'000;
    me::SpscQueue<int> q(1 << 12); // small on purpose to force backpressure

    std::atomic<bool> producer_done{false};
    std::thread producer([&] {
        for (int i = 0; i < N; ++i) {
            while (!q.try_push(i)) {
                std::this_thread::yield(); // queue full, backpressure
            }
        }
        producer_done.store(true, std::memory_order_release);
    });

    std::vector<int> received;
    received.reserve(N);
    int expected = 0;
    bool ok = true;

    while (received.size() < static_cast<std::size_t>(N)) {
        int v;
        if (q.try_pop(v)) {
            if (v != expected) {
                std::printf("FAIL: expected %d got %d at position %zu\n", expected, v, received.size());
                ok = false;
                break;
            }
            expected++;
            received.push_back(v);
        }
    }
    producer.join();

    if (ok && received.size() == static_cast<std::size_t>(N)) {
        std::printf("SPSC queue test passed: %d items, strictly ordered, none lost.\n", N);
        return 0;
    }
    std::printf("SPSC queue test FAILED (%zu/%d received).\n", received.size(), N);
    return 1;
}
