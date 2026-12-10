#include "work_pool.h"

#include <algorithm>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace audio_ext {

namespace {

inline void CpuRelax() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#endif
}

} // namespace

WorkPool::WorkPool(int max_helpers) {
    int count = max_helpers;
    if (count < 0) {
        const unsigned hw = std::thread::hardware_concurrency();
        const int hw_int = hw > 0 ? static_cast<int>(hw) : 1;
        // Cap at 15 helpers (+ caller = 16 threads max), matching AudioManager.cs.
        count = std::clamp(hw_int - 1, 0, 15);
    }

    workers_.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        workers_.emplace_back(&WorkPool::WorkerLoop, this, i);
    }
}

WorkPool::~WorkPool() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_cv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) {
            t.join();
        }
    }
}

void WorkPool::Run(int count, TaskFn fn, void* ctx) noexcept {
    if (count <= 0 || !fn) {
        return;
    }
    if (workers_.empty() || count <= 1) {
        for (int i = 0; i < count; ++i) {
            fn(ctx, i);
        }
        return;
    }

    const int helpers = std::min(static_cast<int>(workers_.size()), count - 1);

    next_index_.store(0, std::memory_order_relaxed);
    remaining_workers_.store(helpers + 1, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        current_fn_ = fn;
        current_ctx_ = ctx;
        item_count_ = count;
        active_helpers_ = helpers;
        ++generation_;
    }
    wake_cv_.notify_all();

    // Caller participates as worker #0.
    ExecuteBatch(fn, ctx, count);

    if (remaining_workers_.fetch_sub(1, std::memory_order_acq_rel) > 1) {
        // Short spin to avoid futex wakeup latency when workers finish within a few microseconds.
        for (int spin = 0; spin < 2000; ++spin) {
            if (remaining_workers_.load(std::memory_order_acquire) == 0) {
                return;
            }
            CpuRelax();
        }
        std::unique_lock<std::mutex> lock(mutex_);
        done_cv_.wait(lock, [this]() {
            return remaining_workers_.load(std::memory_order_acquire) == 0;
        });
    }
}

void WorkPool::WorkerLoop(int worker_id) {
    uint64_t seen_gen = 0;
    for (;;) {
        TaskFn fn = nullptr;
        void* ctx = nullptr;
        int count = 0;

        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_cv_.wait(lock, [this, seen_gen, worker_id]() {
                return stop_ || (generation_ != seen_gen && worker_id < active_helpers_);
            });
            if (stop_) {
                return;
            }
            seen_gen = generation_;
            fn = current_fn_;
            ctx = current_ctx_;
            count = item_count_;
        }

        ExecuteBatch(fn, ctx, count);

        if (remaining_workers_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            std::lock_guard<std::mutex> lock(mutex_);
            done_cv_.notify_one();
        }
    }
}

void WorkPool::ExecuteBatch(TaskFn fn, void* ctx, int count) noexcept {
    for (;;) {
        const int idx = next_index_.fetch_add(1, std::memory_order_relaxed);
        if (idx >= count) {
            break;
        }
        fn(ctx, idx);
    }
}

} // namespace audio_ext
