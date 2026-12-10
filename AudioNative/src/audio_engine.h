#pragma once

#include "audio_mixer.h"
#include "audio_native_api.h"
#include "spsc_queue.h"
#include "work_pool.h"

#include <opus.h>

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

const char* NativeIsaTierName() noexcept;
const char* StaticOpusVersion() noexcept;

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

    bool Init(IVoiceTransport* transport, bool start_worker = true, std::string* err_out = nullptr);
    void Shutdown();

    void SetRunning(bool running) noexcept { running_.store(running, std::memory_order_release); }
    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }

    bool SetOpusComplexity(int32_t complexity);
    int32_t GetOpusComplexity() const noexcept { return complexity_.load(std::memory_order_acquire); }
    bool SetOpusApplication(int32_t application);
    int32_t GetOpusApplication() const noexcept { return application_.load(std::memory_order_acquire); }
    void OpusReset(int32_t slot) noexcept;

    void SetPlayerOnline(int32_t slot, bool online) noexcept;
    void SetOnlineMask(uint64_t mask) noexcept { online_mask_.store(mask, std::memory_order_release); }
    uint64_t GetOnlineMask() const noexcept { return online_mask_.load(std::memory_order_acquire); }

    // Sources & channels API
    audio_source_handle CreateSourceFloats(const float* samples, uint32_t sample_count);
    audio_source_handle CreateSourceBytes(const uint8_t* bytes, uint32_t byte_count);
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

    // Hot paths
    void ProcessTick();
    void OnGameFrameDrain() noexcept;

    void GetStats(audio_native_stats& out) const noexcept;

private:
    struct alignas(64) OpusEncoderSlot {
        std::mutex mutex;
        OpusEncoder* handle = nullptr;
        int32_t applied_application = -1;
        int32_t applied_complexity = -1;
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
    OpusEncoder* GetOrCreateEncoderLocked(OpusEncoderSlot& slot) noexcept;
    std::shared_ptr<NativeAudioChannel> FindChannel(audio_channel_handle h) const;
    std::shared_ptr<const NativeAudioSource> FindSource(audio_source_handle h) const;

    IVoiceTransport* transport_ = nullptr;
    WorkPool work_pool_;

    std::atomic<bool> initialized_{false};
    std::atomic<bool> running_{true};

    // Active Opus config (default: complexity=10, low_delay=true via static hidden libopus 1.5.2)
    std::atomic<int32_t> complexity_{10};
    std::atomic<int32_t> application_{OPUS_APPLICATION_RESTRICTED_LOWDELAY};

    std::atomic<uint64_t> online_mask_{0};
    std::atomic<uint64_t> pending_reset_mask_{0};

    // Lightweight runtime counters
    alignas(64) std::atomic<uint64_t> audio_ticks_{0};
    std::atomic<uint64_t> voice_msgs_built_{0};
    std::atomic<uint64_t> opus_frames_encoded_{0};
    std::atomic<uint64_t> total_opus_bytes_{0};
    alignas(64) std::atomic<uint64_t> main_ticks_{0};
    std::atomic<uint64_t> voice_msgs_sent_{0};

    // Sources & channels registries
    mutable std::mutex sources_mutex_;
    uint32_t next_source_handle_ = 1;
    std::unordered_map<audio_source_handle, std::shared_ptr<const NativeAudioSource>> sources_;

    mutable std::mutex channels_mutex_;
    uint32_t next_channel_handle_ = 1;
    std::vector<std::shared_ptr<NativeAudioChannel>> channels_vec_;
    std::unordered_map<audio_channel_handle, std::shared_ptr<NativeAudioChannel>> channels_by_handle_;
    std::unordered_map<std::string, audio_channel_handle> channel_handles_by_id_;

    // Lazily allocated Opus encoders (up to 64, 1 in uniform broadcast mode)
    std::array<OpusEncoderSlot, kMaxPlayers> encoders_;
    int32_t slot_last_encoder_[kMaxPlayers]{};
    uint64_t encoder_last_tick_[kMaxPlayers]{};
    uint64_t tick_counter_ = 0;
    uint32_t section_number_ = 0;

    // Reusable worker-thread scratch buffers (zero heap allocations on steady-state audio ticks)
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

    // Lock-free SPSC queue: audio worker -> main GameFrame thread
    SpscQueue<QueuedVoiceMsg, 1024> send_queue_;

    // Background 30ms periodic worker thread
#ifdef _WIN32
    void* timer_handle_ = nullptr;
    void* stop_event_handle_ = nullptr;
#else
    int timer_fd_ = -1;
    int stop_event_fd_ = -1;
#endif
    std::atomic<bool> stop_worker_{false};
    std::thread worker_thread_;
};

} // namespace audio_ext
