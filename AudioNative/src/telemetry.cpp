#include "telemetry.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

#if defined(__x86_64__) || defined(_M_X64)
#include <cpuid.h>
#endif

namespace audio_ext {

namespace {

uint64_t MonotonicNs() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

#if defined(__x86_64__) || defined(_M_X64)
bool HasInvariantTsc() noexcept {
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0x80000000u, &eax, &ebx, &ecx, &edx) || eax < 0x80000007u) {
        return false;
    }
    __get_cpuid(0x80000007u, &eax, &ebx, &ecx, &edx);
    return (edx & (1u << 8)) != 0; // Invariant TSC bit
}

// Baseline x86-64 safe ordered TSC read (lfence + rdtsc, ZERO SSE4/RDTSCP requirement!).
inline uint64_t ReadTscOrdered() noexcept {
    uint32_t lo = 0, hi = 0;
    __asm__ volatile("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return (static_cast<uint64_t>(hi) << 32) | lo;
}
#endif

std::string EscapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

void WriteSummary(std::ostringstream& os, const char* name, const PercentileSummary& s, bool comma) {
    os << "    \"" << name << "\": {"
       << "\"p50\": " << std::fixed << std::setprecision(1) << s.p50
       << ", \"p95\": " << s.p95
       << ", \"p99\": " << s.p99
       << ", \"mean\": " << s.mean
       << ", \"n\": " << s.n
       << "}" << (comma ? ",\n" : "\n");
}

} // namespace

LatencyRing::LatencyRing(size_t capacity)
    : capacity_(capacity), mask_(capacity - 1), samples_(capacity, 0) {}

PercentileSummary LatencyRing::Compute() const {
    PercentileSummary out{};
    const uint64_t base = base_.load(std::memory_order_acquire);
    const uint64_t end = count_.load(std::memory_order_acquire);
    if (end <= base) {
        return out;
    }

    const uint64_t window_start = end > capacity_ ? (end - capacity_) : 0;
    const uint64_t start = std::max(base, window_start);
    const size_t n = static_cast<size_t>(end - start);
    if (n == 0) {
        return out;
    }

    std::vector<uint64_t> copy;
    copy.resize(n);

    double sum = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const uint64_t v = samples_[(start + i) & mask_];
        copy[i] = v;
        sum += static_cast<double>(v);
    }

    std::sort(copy.begin(), copy.end());

    auto pct = [&](double p) -> double {
        if (n == 1) return static_cast<double>(copy[0]);
        const double pos = p * static_cast<double>(n - 1);
        const size_t lo = static_cast<size_t>(pos);
        const size_t hi = std::min(lo + 1, n - 1);
        const double frac = pos - static_cast<double>(lo);
        return static_cast<double>(copy[lo]) * (1.0 - frac) + static_cast<double>(copy[hi]) * frac;
    };

    out.p50 = pct(0.50);
    out.p95 = pct(0.95);
    out.p99 = pct(0.99);
    out.mean = sum / static_cast<double>(n);
    out.n = n;
    return out;
}

FastClock::FastClock() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    if (HasInvariantTsc()) {
        const uint64_t m0 = MonotonicNs();
        const uint64_t t0 = ReadTscOrdered();
        timespec req{0, 20000000}; // 20 ms
        nanosleep(&req, nullptr);
        const uint64_t m1 = MonotonicNs();
        const uint64_t t1 = ReadTscOrdered();
        if (m1 > m0 && t1 > t0) {
            ns_per_tick_ = static_cast<double>(m1 - m0) / static_cast<double>(t1 - t0);
            use_rdtsc_ = true;
            return;
        }
    }
#endif
    ns_per_tick_ = 1.0;
    use_rdtsc_ = false;
}

uint64_t FastClock::NowTicks() const noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    if (use_rdtsc_) {
        return ReadTscOrdered();
    }
#endif
    return MonotonicNs();
}

Telemetry::Telemetry()
    : worker_total_ns_(16384),
      worker_mix_dedup_ns_(16384),
      worker_opus_encode_ns_(16384),
      worker_proto_enqueue_ns_(16384),
      main_ontick_ns_(65536),
      main_ontick_send_ns_(16384) {}

void Telemetry::RecordWorkerTick(
    uint64_t total_ns,
    uint64_t mix_dedup_ns,
    uint64_t opus_encode_ns,
    uint64_t proto_enqueue_ns,
    uint64_t msgs_built,
    uint64_t frames_encoded,
    uint64_t opus_bytes,
    uint64_t silk_hybrid_frames,
    uint64_t celt_frames) noexcept
{
    audio_ticks_.fetch_add(1, std::memory_order_relaxed);
    if (msgs_built > 0) {
        voice_msgs_built_.fetch_add(msgs_built, std::memory_order_relaxed);
    }
    if (frames_encoded > 0) {
        opus_frames_encoded_.fetch_add(frames_encoded, std::memory_order_relaxed);
    }
    if (opus_bytes > 0) {
        total_opus_bytes_.fetch_add(opus_bytes, std::memory_order_relaxed);
    }
    if (silk_hybrid_frames > 0) {
        silk_hybrid_frames_.fetch_add(silk_hybrid_frames, std::memory_order_relaxed);
    }
    if (celt_frames > 0) {
        celt_frames_.fetch_add(celt_frames, std::memory_order_relaxed);
    }

    worker_total_ns_.Record(total_ns);
    worker_mix_dedup_ns_.Record(mix_dedup_ns);
    worker_opus_encode_ns_.Record(opus_encode_ns);
    worker_proto_enqueue_ns_.Record(proto_enqueue_ns);
}

void Telemetry::RecordMainTick(uint64_t ontick_ns, uint64_t msgs_sent) noexcept {
    main_ticks_.fetch_add(1, std::memory_order_relaxed);
    main_ontick_ns_.Record(ontick_ns);
    if (msgs_sent > 0) {
        voice_msgs_sent_.fetch_add(msgs_sent, std::memory_order_relaxed);
        main_ontick_send_ns_.Record(ontick_ns);
    }
}

void Telemetry::Reset() noexcept {
    audio_ticks_.store(0, std::memory_order_release);
    voice_msgs_built_.store(0, std::memory_order_release);
    opus_frames_encoded_.store(0, std::memory_order_release);
    total_opus_bytes_.store(0, std::memory_order_release);
    silk_hybrid_frames_.store(0, std::memory_order_release);
    celt_frames_.store(0, std::memory_order_release);
    main_ticks_.store(0, std::memory_order_release);
    voice_msgs_sent_.store(0, std::memory_order_release);

    worker_total_ns_.Reset();
    worker_mix_dedup_ns_.Reset();
    worker_opus_encode_ns_.Reset();
    worker_proto_enqueue_ns_.Reset();
    main_ontick_ns_.Reset();
    main_ontick_send_ns_.Reset();
}

bool Telemetry::DumpJson(const char* path, const TelemetrySnapshotMeta& meta) const {
    if (!path || path[0] == '\0') {
        return false;
    }

    char mask_buf[32];
    std::snprintf(mask_buf, sizeof(mask_buf), "0x%016llx", static_cast<unsigned long long>(meta.online_mask));

    std::ostringstream os;
    os << "{\n";
    os << "  \"impl\": \"native_ext\",\n";
    os << "  \"workload\": \"" << EscapeJson(meta.workload) << "\",\n";
    os << "  \"mode\": \"" << EscapeJson(meta.mode) << "\",\n";
    os << "  \"opus_backend\": \"" << EscapeJson(meta.opus_backend) << "\",\n";
    os << "  \"opus_version\": \"" << EscapeJson(meta.opus_version) << "\",\n";
    os << "  \"opus_complexity\": " << meta.opus_complexity << ",\n";
    os << "  \"opus_application\": " << meta.opus_application << ",\n";
    os << "  \"opus_signal\": " << meta.opus_signal << ",\n";
    os << "  \"opus_prediction_disabled\": " << meta.opus_prediction_disabled << ",\n";
    os << "  \"opus_bitrate\": " << meta.opus_bitrate << ",\n";
    os << "  \"native_isa\": \"" << EscapeJson(meta.native_isa) << "\",\n";
    os << "  \"mixer_isa\": \"" << EscapeJson(meta.mixer_isa) << "\",\n";
    os << "  \"online_mask_hex\": \"" << mask_buf << "\",\n";
    os << "  \"active_players\": " << std::popcount(meta.online_mask) << ",\n";
    os << "  \"engine2_opus_path\": \"" << EscapeJson(meta.engine2_opus_path) << "\",\n";
    os << "  \"audio_ticks\": " << AudioTicks() << ",\n";
    os << "  \"main_ticks\": " << MainTicks() << ",\n";
    os << "  \"voice_msgs_built\": " << VoiceMsgsBuilt() << ",\n";
    os << "  \"voice_msgs_sent\": " << VoiceMsgsSent() << ",\n";
    os << "  \"opus_frames_encoded\": " << OpusFramesEncoded() << ",\n";
    os << "  \"silk_hybrid_frames\": " << SilkHybridFrames() << ",\n";
    os << "  \"celt_frames\": " << CeltFrames() << ",\n";
    os << "  \"total_opus_bytes\": " << TotalOpusBytes() << ",\n";
    os << "  \"stats\": {\n";
    WriteSummary(os, "worker_total_ns", worker_total_ns_.Compute(), true);
    WriteSummary(os, "worker_mix_dedup_ns", worker_mix_dedup_ns_.Compute(), true);
    WriteSummary(os, "worker_opus_encode_ns", worker_opus_encode_ns_.Compute(), true);
    WriteSummary(os, "worker_proto_enqueue_ns", worker_proto_enqueue_ns_.Compute(), true);
    WriteSummary(os, "main_ontick_ns", main_ontick_ns_.Compute(), true);
    WriteSummary(os, "main_ontick_send_ns", main_ontick_send_ns_.Compute(), false);
    os << "  }\n";
    os << "}\n";

    std::ofstream f(path, std::ios::out | std::ios::trunc);
    if (!f.is_open()) {
        return false;
    }
    f << os.str();
    f.flush();
    return f.good();
}

} // namespace audio_ext
