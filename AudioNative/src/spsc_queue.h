#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace audio_ext {

// Cache-line-padded lock-free bounded SPSC ring queue.
// Capacity must be a power of 2 (usable slots = Capacity - 1).
template <typename T, size_t Capacity>
class SpscQueue {
    static_assert((Capacity >= 2) && ((Capacity & (Capacity - 1)) == 0), "Capacity must be a power of 2");
    static_assert(std::is_trivially_copyable_v<T>, "SpscQueue element must be trivially copyable");

public:
    static constexpr size_t kCapacity = Capacity;
    static constexpr size_t kMask = Capacity - 1;

    SpscQueue() noexcept = default;
    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    // Producer-only. Returns false if full.
    bool TryPush(const T& item) noexcept {
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t next = (head + 1) & kMask;
        if (next == tail_.load(std::memory_order_acquire)) {
            return false;
        }
        ring_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    // Consumer-only fast empty check (single acquire load).
    bool IsEmpty() const noexcept {
        const size_t tail = tail_.load(std::memory_order_relaxed);
        return tail == head_.load(std::memory_order_acquire);
    }

    // Consumer-only. Returns false if empty.
    bool TryPop(T& out) noexcept {
        const size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) {
            return false;
        }
        out = ring_[tail];
        tail_.store((tail + 1) & kMask, std::memory_order_release);
        return true;
    }

    size_t SizeApprox() const noexcept {
        const size_t head = head_.load(std::memory_order_acquire);
        const size_t tail = tail_.load(std::memory_order_acquire);
        return (head - tail) & kMask;
    }

private:
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
    alignas(64) T ring_[Capacity]{};
};

} // namespace audio_ext
