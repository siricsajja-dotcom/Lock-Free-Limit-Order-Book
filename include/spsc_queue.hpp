#pragma once
#include <atomic>
#include <vector>
#include <cstddef>

namespace me {

// --------------------------------------------------------------------------
// SpscQueue<T>
//
// Single-producer / single-consumer lock-free ring buffer. This is what
// backs the engine's "single-writer-thread" architecture: any number of
// gateway/producer threads can each own their own SpscQueue into the one
// matching thread, which drains them in round-robin. No mutex is taken on
// the hot path in either direction — coordination is two atomics
// (head/tail) with acquire/release ordering, which is enough for a single
// producer and single consumer to never race on the same slot.
//
// Capacity is rounded up to a power of two so index wraparound is a cheap
// bitmask instead of a modulo.
// --------------------------------------------------------------------------
template <typename T>
class SpscQueue {
public:
    explicit SpscQueue(std::size_t capacity_pow2_hint = 1u << 16) {
        std::size_t cap = 1;
        while (cap < capacity_pow2_hint) cap <<= 1;
        capacity_ = cap;
        mask_ = cap - 1;
        buf_.resize(cap);
    }

    // Producer side. Returns false if the queue is full (caller decides
    // whether to spin, drop, or block).
    bool try_push(const T& item) {
        std::size_t head = head_.load(std::memory_order_relaxed);
        std::size_t next = (head + 1) & mask_;
        if (next == tail_.load(std::memory_order_acquire)) {
            return false; // full
        }
        buf_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    // Consumer side (the matching thread). Returns false if empty.
    bool try_pop(T& out) {
        std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) {
            return false; // empty
        }
        out = buf_[tail];
        tail_.store((tail + 1) & mask_, std::memory_order_release);
        return true;
    }

    std::size_t capacity() const { return capacity_; }

private:
    std::vector<T> buf_;
    std::size_t capacity_;
    std::size_t mask_;
    // Padded to avoid false sharing between producer and consumer cache lines.
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
};

} // namespace me
