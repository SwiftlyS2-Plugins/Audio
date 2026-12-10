#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace audio_ext {

struct PercentileSummary {
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double mean = 0.0;
    uint64_t n = 0;
};

// Fixed-capacity single-writer lock-free sample ring (zero allocations on hot path).
class LatencyRing {
public:
    explicit LatencyRing(size_t capacity);

    void Record(uint64_t ns) noexcept {
        const uint64_t idx = count_.load(std::memory_order_relaxed);
        samples_[idx & mask_] = ns;
        count_.store(idx + 1, std::memory_order_release);
    }

    void Reset() noexcept {
        base_.store(count_.load(std::memory_order_acquire), std::memory_order_release);
    }

    PercentileSummary Compute() const;

private:
    size_t capacity_;
    size_t mask_;
    std::vector<uint64_t> samples_;
    alignas(64) std::atomic<uint64_t> count_{0};
    alignas(64) std::atomic<uint64_t> base_{0};
};

// High-precision TSC clock calibrated once against CLOCK_MONOTONIC.
class FastClock {
public:
    FastClock() noexcept;

    uint64_t NowTicks() const noexcept;
    uint64_t TicksToNs(uint64_t delta_ticks) const noexcept {
        return static_cast<uint64_t>(static_cast<double>(delta_ticks) * ns_per_tick_ + 0.5);
    }

    double NsPerTick() const noexcept { return ns_per_tick_; }
    bool UsesRdtsc() const noexcept { return use_rdtsc_; }

private:
    double ns_per_tick_ = 1.0;
    bool use_rdtsc_ = false;
};

struct TelemetrySnapshotMeta {
    std::string workload;
    std::string mode;
    std::string opus_backend;
    std::string opus_version;
    std::string native_isa;
    std::string mixer_isa;
    std::string engine2_opus_path;
    int32_t opus_complexity = 5;
    int32_t opus_application = 2051;
    int32_t opus_signal = -1000;
    int32_t opus_prediction_disabled = 0;
    int32_t opus_bitrate = 0;
    uint64_t online_mask = 0;
};

class Telemetry {
public:
    Telemetry();

    const FastClock& Clock() const noexcept { return clock_; }

    // Worker-thread single-writer counters & latencies.
    void RecordWorkerTick(
        uint64_t total_ns,
        uint64_t mix_dedup_ns,
        uint64_t opus_encode_ns,
        uint64_t proto_enqueue_ns,
        uint64_t msgs_built,
        uint64_t frames_encoded,
        uint64_t opus_bytes,
        uint64_t silk_hybrid_frames = 0,
        uint64_t celt_frames = 0) noexcept;

    // Main-thread single-writer counters & latencies.
    void RecordMainTick(uint64_t ontick_ns, uint64_t msgs_sent) noexcept;

    void Reset() noexcept;

    uint64_t AudioTicks() const noexcept { return audio_ticks_.load(std::memory_order_relaxed); }
    uint64_t MainTicks() const noexcept { return main_ticks_.load(std::memory_order_relaxed); }
    uint64_t VoiceMsgsBuilt() const noexcept { return voice_msgs_built_.load(std::memory_order_relaxed); }
    uint64_t VoiceMsgsSent() const noexcept { return voice_msgs_sent_.load(std::memory_order_relaxed); }
    uint64_t OpusFramesEncoded() const noexcept { return opus_frames_encoded_.load(std::memory_order_relaxed); }
    uint64_t TotalOpusBytes() const noexcept { return total_opus_bytes_.load(std::memory_order_relaxed); }
    uint64_t SilkHybridFrames() const noexcept { return silk_hybrid_frames_.load(std::memory_order_relaxed); }
    uint64_t CeltFrames() const noexcept { return celt_frames_.load(std::memory_order_relaxed); }

    bool DumpJson(const char* path, const TelemetrySnapshotMeta& meta) const;

private:
    FastClock clock_;

    alignas(64) std::atomic<uint64_t> audio_ticks_{0};
    alignas(64) std::atomic<uint64_t> voice_msgs_built_{0};
    alignas(64) std::atomic<uint64_t> opus_frames_encoded_{0};
    alignas(64) std::atomic<uint64_t> total_opus_bytes_{0};
    alignas(64) std::atomic<uint64_t> silk_hybrid_frames_{0};
    alignas(64) std::atomic<uint64_t> celt_frames_{0};

    alignas(64) std::atomic<uint64_t> main_ticks_{0};
    alignas(64) std::atomic<uint64_t> voice_msgs_sent_{0};

    LatencyRing worker_total_ns_;
    LatencyRing worker_mix_dedup_ns_;
    LatencyRing worker_opus_encode_ns_;
    LatencyRing worker_proto_enqueue_ns_;
    LatencyRing main_ontick_ns_;
    LatencyRing main_ontick_send_ns_;
};

} // namespace audio_ext
