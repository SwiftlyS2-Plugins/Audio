#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace audio_ext {

// Persistent native work-stealing batch dispatcher.
// Zero allocations per batch; caller participates as worker #0.
class WorkPool {
public:
    using TaskFn = void (*)(void* ctx, int index) noexcept;

    explicit WorkPool(int max_helpers = -1);
    ~WorkPool();

    WorkPool(const WorkPool&) = delete;
    WorkPool& operator=(const WorkPool&) = delete;

    // Runs fn(ctx, 0..count-1) across up to min(helpers, count-1) worker threads + caller thread.
    // Returns once all items are complete.
    void Run(int count, TaskFn fn, void* ctx) noexcept;

    int HelperCount() const noexcept { return static_cast<int>(workers_.size()); }

private:
    void WorkerLoop(int worker_id);
    void ExecuteBatch(TaskFn fn, void* ctx, int count) noexcept;

    std::vector<std::thread> workers_;
    std::mutex mutex_;
    std::condition_variable wake_cv_;
    std::condition_variable done_cv_;

    bool stop_ = false;
    uint64_t generation_ = 0;
    int active_helpers_ = 0;
    int item_count_ = 0;
    TaskFn current_fn_ = nullptr;
    void* current_ctx_ = nullptr;

    alignas(64) std::atomic<int> next_index_{0};
    alignas(64) std::atomic<int> remaining_workers_{0};
};

} // namespace audio_ext
