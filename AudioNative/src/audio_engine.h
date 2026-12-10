#pragma once

#include "audio_mixer.h"
#include "audio_native_api.h"
#include "config_loader.h"
#include "engine2_opus.h"
#include "spsc_queue.h"
#include "telemetry.h"
#include "work_pool.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace audio_ext {

constexpr int kMaxPlayers = AUDIO_NATIVE_MAX_PLAYERS;
constexpr int kFrameSize = AUDIO_NATIVE_FRAME_SIZE;
constexpr int kMaxPackets = AUDIO_NATIVE_MAX_PACKETS;
constexpr int kOpusMaxBytes = AUDIO_NATIVE_OPUS_MAX_BYTES;
constexpr int kGroupBufferBytes = ((kOpusMaxBytes * kMaxPackets) + 63) & ~63;
constexpr int kTickIntervalMs = AUDIO_NATIVE_TICK_MS;
constexpr int kParallelGroupThreshold = 2;

enum class PerfMode : int32_t {
    Quality = AUDIO_MODE_QUALITY,
    Balanced = AUDIO_MODE_BALANCED,
    Performance = AUDIO_MODE_PERFORMANCE,
    Extreme = AUDIO_MODE_EXTREME,
};

const char* PerfModeName(PerfMode mode) noexcept;
bool ParsePerfMode(const char* name, PerfMode& out) noexcept;
const char* NativeIsaTierName() noexcept;

class IVoiceTransport {
public:
    virtual ~IVoiceTransport() = default;
    virtual bool AllocateVoiceMessage(void*& out_cmsg, void*& out_proto) noexcept = 0;
    virtual void SendAndDestroyVoiceMessage(void* cmsg, uint64_t recipients_mask) noexcept = 0;
    virtual void DestroyVoiceMessage(void* cmsg) noexcept = 0;
};

struct QueuedVoiceMsg {
    void* cmsg = nullptr;
    uint64_t recipients_mask = 0;
};

struct NativeAudioSource {
    std::vector<float> samples; // 48kHz mono F32LE
    int32_t frame_count = 0;

    static std::shared_ptr<NativeAudioSource> FromFloats(const float* data, size_t count);
    static std::shared_ptr<NativeAudioSource> FromBytes(const uint8_t* bytes, size_t byte_count);
    static std::shared_ptr<NativeAudioSource> FromFile(const char* path);
};

struct ChannelSnapshot {
    std::shared_ptr<const NativeAudioSource> source;
    int32_t frame_count = 0;
    uint32_t epoch = 0;
    uint64_t audible_mask = 0;
    bool is_uniform = false;
    int32_t uniform_cursor = 0;
    float uniform_volume = 1.0f;
    int32_t snapshot_offset = 0;
};

class NativeAudioChannel {
public:
    explicit NativeAudioChannel(std::string id);

    const std::string& Id() const noexcept { return id_; }

    void SetSource(std::shared_ptr<const NativeAudioSource> src);
    void Play(int slot);
    void PlayAll();
    void Stop(int slot);
    void StopAll();
    void Pause(int slot);
    void PauseAll();
    void Resume(int slot);
    void ResumeAll();
    void Reset(int slot);
    void ResetAll();
    void SetVolume(int slot, float vol);
    void SetVolumeAll(float vol);
    float GetVolume(int slot) const;
    void Mute(int slot);
    void Unmute(int slot);
    void MuteAll();
    void UnmuteAll();

    bool HasPotentialWork() const noexcept {
        return unpaused_mask_atomic_.load(std::memory_order_relaxed) != 0 &&
               has_source_atomic_.load(std::memory_order_relaxed);
    }

    bool SnapshotForTick(
        uint64_t online_mask,
        int32_t* snap_cursors_out,
        float* snap_volumes_out,
        int32_t snap_base_offset,
        ChannelSnapshot& out,
        bool& out_has_audible) const;

    void AdvanceFrames(int32_t steps, int32_t frame_count, uint32_t expected_epoch);

    uint64_t ConsumePendingResetMask() noexcept {
        return pending_reset_mask_.exchange(0ull, std::memory_order_acq_rel);
    }

private:
    bool AreCursorsUniformLocked(uint64_t mask, int32_t expected) const noexcept;
    bool AreVolumesUniformLocked(uint64_t mask, float expected) const noexcept;

    std::string id_;
    mutable std::mutex mutex_;
    std::shared_ptr<const NativeAudioSource> source_;
    alignas(64) int32_t cursors_[kMaxPlayers]{};
    alignas(64) float volumes_[kMaxPlayers]{};
    uint64_t unpaused_mask_ = 0;
    uint64_t unmuted_mask_ = ~0ull;
    uint32_t state_epoch_ = 0;
    bool uniform_cursor_ = true;

    std::atomic<uint64_t> unpaused_mask_atomic_{0};
    std::atomic<bool> has_source_atomic_{false};
    std::atomic<uint64_t> pending_reset_mask_{0};
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool Init(
        IVoiceTransport* transport,
        const char* explicit_engine2_path = nullptr,
        bool start_worker = true,
        std::string* err_out = nullptr);

    void ApplyConfig(const NativeAudioConfig& cfg);
    void Shutdown();

    void SetRunning(bool running) noexcept { running_.store(running, std::memory_order_release); }
    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }

    // Performance mode, backend, and individual Opus controls
    bool SetMode(PerfMode mode);
    PerfMode GetMode() const noexcept { return mode_.load(std::memory_order_acquire); }
    bool SetOpusBackend(OpusBackendKind backend);
    OpusBackendKind GetOpusBackend() const noexcept { return active_backend_.load(std::memory_order_acquire); }
    bool HasEngine2Backend() const noexcept { return engine2_opus_api_.IsLoaded(); }
    bool HasStaticBackend() const noexcept { return static_opus_api_.IsLoaded(); }

    bool SetOpusComplexity(int32_t complexity);
    int32_t GetOpusComplexity() const noexcept { return complexity_.load(std::memory_order_acquire); }
    bool SetOpusApplication(int32_t application);
    int32_t GetOpusApplication() const noexcept { return application_.load(std::memory_order_acquire); }
    bool SetOpusSignal(int32_t signal);
    int32_t GetOpusSignal() const noexcept { return signal_.load(std::memory_order_acquire); }
    bool SetOpusPredictionDisabled(int32_t disabled);
    int32_t GetOpusPredictionDisabled() const noexcept { return prediction_disabled_.load(std::memory_order_acquire); }
    bool SetOpusBitrate(int32_t bitrate_bps);
    int32_t GetOpusBitrate() const noexcept { return bitrate_.load(std::memory_order_acquire); }

    void OpusReset(int32_t slot) noexcept;

    // Online player mask management
    void SetPlayerOnline(int32_t slot, bool online) noexcept;
    void SetOnlineMask(uint64_t mask) noexcept { online_mask_.store(mask, std::memory_order_release); }
    void SetOnlineMaskOverride(bool enabled, uint64_t mask) noexcept;
    uint64_t GetEffectiveOnlineMask() const noexcept;

    // Sources & channels API
    audio_source_handle CreateSourceFloats(const float* samples, uint32_t sample_count);
    audio_source_handle CreateSourceBytes(const uint8_t* bytes, uint32_t byte_count);
    audio_source_handle CreateSourceFromFile(const char* path);
    void DestroySource(audio_source_handle handle);
    int32_t GetSourceFrameCount(audio_source_handle handle) const;

    audio_channel_handle UseChannel(const char* id);
    bool ChannelSetSource(audio_channel_handle ch, audio_source_handle src);
    bool ChannelPlay(audio_channel_handle ch, int32_t slot);
    bool ChannelPlayAll(audio_channel_handle ch);
    bool ChannelStop(audio_channel_handle ch, int32_t slot);
    bool ChannelStopAll(audio_channel_handle ch);
    bool ChannelPause(audio_channel_handle ch, int32_t slot);
    bool ChannelPauseAll(audio_channel_handle ch);
    bool ChannelResume(audio_channel_handle ch, int32_t slot);
    bool ChannelResumeAll(audio_channel_handle ch);
    bool ChannelReset(audio_channel_handle ch, int32_t slot);
    bool ChannelResetAll(audio_channel_handle ch);
    bool ChannelSetVolume(audio_channel_handle ch, int32_t slot, float vol);
    bool ChannelSetVolumeAll(audio_channel_handle ch, float vol);
    float ChannelGetVolume(audio_channel_handle ch, int32_t slot) const;
    bool ChannelMute(audio_channel_handle ch, int32_t slot);
    bool ChannelUnmute(audio_channel_handle ch, int32_t slot);
    bool ChannelMuteAll(audio_channel_handle ch);
    bool ChannelUnmuteAll(audio_channel_handle ch);

    // Benchmark commands (matching @bench-runner #20/#21 contract)
    bool BenchLoad(const char* ch1_path, const char* ch2_path);
    bool BenchMode(const char* mode, const char* backend, int32_t bitrate_bps, const char* signal);
    bool BenchStart(const char* workload);
    bool BenchStop();

    // Hot paths
    void ProcessTick();
    void OnGameFrameDrain() noexcept;

    // Telemetry & inspection
    void GetStats(audio_native_stats& out) const noexcept;
    void ResetStats() noexcept { telemetry_.Reset(); }
    bool DumpStatsJson(const char* path) const;
    const Engine2OpusApi& ActiveOpusApi() const noexcept;
    const Engine2OpusApi& Engine2Api() const noexcept { return engine2_opus_api_; }
    const Engine2OpusApi& StaticApi() const noexcept { return static_opus_api_; }
    Telemetry& GetTelemetry() noexcept { return telemetry_; }

private:
    struct alignas(64) OpusEncoderSlot {
        std::mutex mutex;
        OpusEncoderOpaque* handle = nullptr;
        OpusBackendKind applied_backend = OpusBackendKind::Static;
        int32_t applied_application = -1;
        int32_t applied_complexity = -1;
        int32_t applied_signal = 0;
        int32_t applied_prediction_disabled = -1;
        int32_t applied_bitrate = -9999;
        std::atomic<int32_t> pending_reset{0};
    };

    struct GroupWorkItem {
        uint64_t member_mask = 0;
        int32_t rep_slot = 0;
        int32_t encoder_id = 0;
    };

    struct alignas(64) EncodedGroupResult {
        uint64_t recipients_mask = 0;
        int32_t buffer_index = 0;
        int32_t packet_count = 0;
        uint32_t offsets[kMaxPackets]{};
        uint64_t mix_ticks = 0;
        uint32_t silk_hybrid_frames = 0;
        uint32_t celt_frames = 0;
    };

    struct UnpausedRef {
        std::shared_ptr<NativeAudioChannel> channel;
        int32_t frame_count = 0;
        uint32_t epoch = 0;
    };

    void WorkerThreadMain();
    bool HasAnyWorkFast() const noexcept;
    int BuildGroups(int active_count, uint64_t union_audible_mask);
    bool AreSlotsEqual(int active_count, int slot_a, int slot_b) const noexcept;
    void AssignEncoders(int group_count);
    void EncodeGroup(int g) noexcept;
    static void EncodeGroupTrampoline(void* ctx, int g) noexcept;
    const Engine2OpusApi& ApiForBackend(OpusBackendKind kind) const noexcept;
    OpusEncoderOpaque* GetOrCreateEncoderLocked(OpusEncoderSlot& slot, const Engine2OpusApi*& out_api) noexcept;
    std::shared_ptr<NativeAudioChannel> FindChannel(audio_channel_handle h) const;
    std::shared_ptr<const NativeAudioSource> FindSource(audio_source_handle h) const;

    Engine2OpusApi static_opus_api_;
    Engine2OpusApi engine2_opus_api_;
    IVoiceTransport* transport_ = nullptr;
    Telemetry telemetry_;
    WorkPool work_pool_;

    std::atomic<bool> initialized_{false};
    std::atomic<bool> running_{true};

    // Active Opus config (default: complexity=10, low_delay=true + Static libopus 1.5.2)
    std::atomic<PerfMode> mode_{PerfMode::Balanced};
    std::atomic<OpusBackendKind> active_backend_{OpusBackendKind::Static};
    std::atomic<int32_t> complexity_{10};
    std::atomic<int32_t> application_{kOpusApplicationRestrictedLowdelay};
    std::atomic<int32_t> signal_{kOpusAuto};
    std::atomic<int32_t> prediction_disabled_{0};
    std::atomic<int32_t> bitrate_{0}; // 0 => OPUS_AUTO (-1000)

    std::atomic<uint64_t> pending_reset_mask_{0};

    alignas(64) std::atomic<uint64_t> online_mask_{0};
    std::atomic<bool> online_mask_override_enabled_{false};
    std::atomic<uint64_t> online_mask_override_value_{0};

    mutable std::mutex workload_mutex_;
    std::string current_workload_ = "idle";

    mutable std::mutex sources_mutex_;
    uint32_t next_source_handle_ = 1;
    std::unordered_map<audio_source_handle, std::shared_ptr<const NativeAudioSource>> sources_;

    mutable std::mutex channels_mutex_;
    uint32_t next_channel_handle_ = 1;
    std::vector<std::shared_ptr<NativeAudioChannel>> channels_vec_;
    std::unordered_map<audio_channel_handle, std::shared_ptr<NativeAudioChannel>> channels_by_handle_;
    std::unordered_map<std::string, audio_channel_handle> channel_handles_by_id_;

    audio_channel_handle bench_ch1_ = AUDIO_INVALID_HANDLE;
    audio_channel_handle bench_ch2_ = AUDIO_INVALID_HANDLE;
    audio_source_handle bench_src1_ = AUDIO_INVALID_HANDLE;
    audio_source_handle bench_src2_ = AUDIO_INVALID_HANDLE;

    std::array<OpusEncoderSlot, kMaxPlayers> encoders_;
    int32_t slot_last_encoder_[kMaxPlayers]{};
    uint64_t encoder_last_tick_[kMaxPlayers]{};
    uint64_t tick_counter_ = 0;
    uint32_t section_number_ = 0;

    // Worker-only reusable scratch buffers (zero per-tick heap allocation).
    std::vector<std::shared_ptr<NativeAudioChannel>> channels_scratch_;
    std::vector<ChannelSnapshot> active_snaps_;
    std::vector<UnpausedRef> unpaused_refs_;
    std::vector<int32_t> snap_cursors_;
    std::vector<float> snap_volumes_;
    int active_count_ = 0;

    GroupWorkItem group_work_[kMaxPlayers]{};
    EncodedGroupResult group_results_[kMaxPlayers]{};
    alignas(64) float group_mix_bufs_[kMaxPlayers][kFrameSize]{};
    alignas(64) uint8_t group_opus_bufs_[kMaxPlayers][kGroupBufferBytes]{};

    SpscQueue<QueuedVoiceMsg, 1024> send_queue_;

    int timer_fd_ = -1;
    int stop_event_fd_ = -1;
    std::atomic<bool> stop_worker_{false};
    std::thread worker_thread_;
};

} // namespace audio_ext
