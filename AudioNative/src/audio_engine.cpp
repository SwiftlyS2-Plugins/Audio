#include "audio_engine.h"
#include "voice_proto.h"

#include <algorithm>
#include <bit>
#include <cstring>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <chrono>
#else
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>
#endif

#ifndef AUDIO_NATIVE_TIER_NAME
#define AUDIO_NATIVE_TIER_NAME "compat"
#endif

namespace audio_ext {

namespace {

inline uint32_t NormalizeFloatBits(float v) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits == 0x80000000u ? 0u : bits;
}

} // namespace

const char* NativeIsaTierName() noexcept {
    return AUDIO_NATIVE_TIER_NAME;
}

const char* StaticOpusVersion() noexcept {
    const char* v = opus_get_version_string();
    return v ? v : "libopus";
}

// ============================================================================
// NativeAudioSource
// ============================================================================

std::shared_ptr<NativeAudioSource> NativeAudioSource::FromFloats(const float* data, size_t count) {
    if (!data || count < static_cast<size_t>(kFrameSize)) {
        return nullptr;
    }
    auto src = std::make_shared<NativeAudioSource>();
    src->frame_count = static_cast<int32_t>(count / static_cast<size_t>(kFrameSize));
    const size_t usable = static_cast<size_t>(src->frame_count) * static_cast<size_t>(kFrameSize);
    src->samples.resize(usable);
    std::memcpy(src->samples.data(), data, usable * sizeof(float));
    return src;
}

std::shared_ptr<NativeAudioSource> NativeAudioSource::FromBytes(const uint8_t* bytes, size_t byte_count) {
    if (!bytes || byte_count < static_cast<size_t>(AUDIO_NATIVE_FRAME_BYTES)) {
        return nullptr;
    }
    const size_t sample_count = byte_count / sizeof(float);
    auto src = std::make_shared<NativeAudioSource>();
    src->frame_count = static_cast<int32_t>(sample_count / static_cast<size_t>(kFrameSize));
    const size_t usable_samples = static_cast<size_t>(src->frame_count) * static_cast<size_t>(kFrameSize);
    src->samples.resize(usable_samples);
    std::memcpy(src->samples.data(), bytes, usable_samples * sizeof(float));
    return src;
}

// ============================================================================
// NativeAudioChannel
// ============================================================================

NativeAudioChannel::NativeAudioChannel(std::string id) : id_(std::move(id)) {
    std::fill(std::begin(volumes_), std::end(volumes_), 1.0f);
    std::fill(std::begin(cursors_), std::end(cursors_), 0);
}

void NativeAudioChannel::SetSource(std::shared_ptr<const NativeAudioSource> src) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        source_ = std::move(src);
        ++state_epoch_;
        has_source_atomic_.store(source_ != nullptr, std::memory_order_release);
    }
    pending_reset_mask_.store(~0ull, std::memory_order_release);
}

void NativeAudioChannel::Play(int slot) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    const uint64_t bit = 1ull << slot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cursors_[slot] = 0;
        uniform_cursor_ = false;
        ++state_epoch_;
        unpaused_mask_ |= bit;
        unpaused_mask_atomic_.store(unpaused_mask_, std::memory_order_release);
    }
    pending_reset_mask_.fetch_or(bit, std::memory_order_release);
}

void NativeAudioChannel::PlayAll() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::fill(std::begin(cursors_), std::end(cursors_), 0);
        uniform_cursor_ = true;
        ++state_epoch_;
        unpaused_mask_ = ~0ull;
        unpaused_mask_atomic_.store(unpaused_mask_, std::memory_order_release);
    }
    pending_reset_mask_.store(~0ull, std::memory_order_release);
}

void NativeAudioChannel::Stop(int slot) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    const uint64_t bit = 1ull << slot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        unpaused_mask_ &= ~bit;
        cursors_[slot] = 0;
        uniform_cursor_ = false;
        ++state_epoch_;
        unpaused_mask_atomic_.store(unpaused_mask_, std::memory_order_release);
    }
    pending_reset_mask_.fetch_or(bit, std::memory_order_release);
}

void NativeAudioChannel::StopAll() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        unpaused_mask_ = 0;
        std::fill(std::begin(cursors_), std::end(cursors_), 0);
        uniform_cursor_ = true;
        ++state_epoch_;
        unpaused_mask_atomic_.store(0, std::memory_order_release);
    }
    pending_reset_mask_.store(~0ull, std::memory_order_release);
}

void NativeAudioChannel::Pause(int slot) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    unpaused_mask_ &= ~(1ull << slot);
    uniform_cursor_ = false;
    unpaused_mask_atomic_.store(unpaused_mask_, std::memory_order_release);
}

void NativeAudioChannel::PauseAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    unpaused_mask_ = 0;
    unpaused_mask_atomic_.store(0, std::memory_order_release);
}

void NativeAudioChannel::Resume(int slot) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    unpaused_mask_ |= (1ull << slot);
    uniform_cursor_ = false;
    unpaused_mask_atomic_.store(unpaused_mask_, std::memory_order_release);
}

void NativeAudioChannel::ResumeAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    unpaused_mask_ = ~0ull;
    unpaused_mask_atomic_.store(unpaused_mask_, std::memory_order_release);
}

void NativeAudioChannel::Reset(int slot) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    const uint64_t bit = 1ull << slot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cursors_[slot] = 0;
        uniform_cursor_ = false;
        ++state_epoch_;
    }
    pending_reset_mask_.fetch_or(bit, std::memory_order_release);
}

void NativeAudioChannel::ResetAll() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::fill(std::begin(cursors_), std::end(cursors_), 0);
        uniform_cursor_ = true;
        ++state_epoch_;
    }
    pending_reset_mask_.store(~0ull, std::memory_order_release);
}

void NativeAudioChannel::SetVolume(int slot, float vol) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    volumes_[slot] = vol;
}

void NativeAudioChannel::SetVolumeAll(float vol) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::fill(std::begin(volumes_), std::end(volumes_), vol);
}

float NativeAudioChannel::GetVolume(int slot) const {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return 0.0f;
    std::lock_guard<std::mutex> lock(mutex_);
    return volumes_[slot];
}

void NativeAudioChannel::Mute(int slot) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    unmuted_mask_ &= ~(1ull << slot);
}

void NativeAudioChannel::Unmute(int slot) {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    unmuted_mask_ |= (1ull << slot);
}

void NativeAudioChannel::MuteAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    unmuted_mask_ = 0;
}

void NativeAudioChannel::UnmuteAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    unmuted_mask_ = ~0ull;
}

bool NativeAudioChannel::AreCursorsUniformLocked(uint64_t mask, int32_t expected) const noexcept {
    if (uniform_cursor_) {
        return true;
    }
    uint64_t m = mask;
    while (m != 0) {
        const int slot = std::countr_zero(m);
        m &= m - 1;
        if (cursors_[slot] != expected) {
            return false;
        }
    }
    return true;
}

bool NativeAudioChannel::AreVolumesUniformLocked(uint64_t mask, float expected) const noexcept {
    const uint32_t exp_bits = NormalizeFloatBits(expected);
    if (mask == ~0ull) {
        for (int i = 0; i < kMaxPlayers; ++i) {
            if (NormalizeFloatBits(volumes_[i]) != exp_bits) {
                return false;
            }
        }
        return true;
    }
    uint64_t m = mask;
    while (m != 0) {
        const int slot = std::countr_zero(m);
        m &= m - 1;
        if (NormalizeFloatBits(volumes_[slot]) != exp_bits) {
            return false;
        }
    }
    return true;
}

bool NativeAudioChannel::SnapshotForTick(
    uint64_t online_mask,
    int32_t* snap_cursors_out,
    float* snap_volumes_out,
    int32_t snap_base_offset,
    ChannelSnapshot& out,
    bool& out_has_audible) const
{
    out_has_audible = false;
    std::lock_guard<std::mutex> lock(mutex_);

    if (unpaused_mask_ == 0 || !source_) {
        return false;
    }

    out.source = source_;
    out.frame_count = source_->frame_count;
    out.epoch = state_epoch_;

    if (out.frame_count <= 0 || online_mask == 0) {
        return true;
    }

    uint64_t audible = unpaused_mask_ & unmuted_mask_ & online_mask;
    if (audible == 0) {
        return true;
    }

    const int first = std::countr_zero(audible);
    const int32_t first_cur = cursors_[first];
    const float first_vol = volumes_[first];

    const bool single_player = (audible & (audible - 1)) == 0;
    const bool is_uniform = single_player ||
        (AreCursorsUniformLocked(audible, first_cur) && AreVolumesUniformLocked(audible, first_vol));

    if (is_uniform) {
        if (static_cast<uint32_t>(first_cur) >= static_cast<uint32_t>(out.frame_count)) {
            return true;
        }
        out.audible_mask = audible;
        out.is_uniform = true;
        out.uniform_cursor = first_cur;
        out.uniform_volume = first_vol;
        out.snapshot_offset = 0;
        out_has_audible = true;
        return true;
    }

    std::memcpy(snap_cursors_out + snap_base_offset, cursors_, sizeof(cursors_));
    std::memcpy(snap_volumes_out + snap_base_offset, volumes_, sizeof(volumes_));

    uint64_t valid_mask = 0;
    uint64_t m = audible;
    while (m != 0) {
        const int slot = std::countr_zero(m);
        m &= m - 1;
        if (static_cast<uint32_t>(cursors_[slot]) < static_cast<uint32_t>(out.frame_count)) {
            valid_mask |= (1ull << slot);
        }
    }

    if (valid_mask == 0) {
        return true;
    }

    out.audible_mask = valid_mask;
    out.is_uniform = false;
    out.uniform_cursor = 0;
    out.uniform_volume = 0.0f;
    out.snapshot_offset = snap_base_offset;
    out_has_audible = true;
    return true;
}

void NativeAudioChannel::AdvanceFrames(int32_t steps, int32_t frame_count, uint32_t expected_epoch) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_epoch_ != expected_epoch || unpaused_mask_ == 0) {
        return;
    }
    if (uniform_cursor_ && unpaused_mask_ == ~0ull) {
        const int32_t c = cursors_[0];
        if (static_cast<uint32_t>(c) < static_cast<uint32_t>(frame_count)) {
            const int32_t next = std::min(c + steps, frame_count);
            std::fill(std::begin(cursors_), std::end(cursors_), next);
        }
        return;
    }
    uint64_t m = unpaused_mask_;
    while (m != 0) {
        const int slot = std::countr_zero(m);
        m &= m - 1;
        const int32_t c = cursors_[slot];
        if (static_cast<uint32_t>(c) < static_cast<uint32_t>(frame_count)) {
            cursors_[slot] = std::min(c + steps, frame_count);
        }
    }
}

// ============================================================================
// AudioEngine
// ============================================================================

AudioEngine::AudioEngine() {
    std::fill(std::begin(slot_last_encoder_), std::end(slot_last_encoder_), -1);
    std::fill(std::begin(encoder_last_tick_), std::end(encoder_last_tick_), 0ull);

    channels_scratch_.reserve(8);
    active_snaps_.reserve(8);
    unpaused_refs_.reserve(8);
    snap_cursors_.resize(8 * kMaxPlayers, 0);
    snap_volumes_.resize(8 * kMaxPlayers, 1.0f);
}

AudioEngine::~AudioEngine() {
    Shutdown();
}

bool AudioEngine::Init(IVoiceTransport* transport, bool start_worker, std::string* err_out) {
    if (initialized_.load(std::memory_order_acquire)) {
        return true;
    }
    if (!transport) {
        if (err_out) *err_out = "Null voice transport";
        return false;
    }

    (void)GetMixerDispatch();

    transport_ = transport;
    stop_worker_.store(false, std::memory_order_release);

    if (start_worker) {
#ifdef _WIN32
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
        HANDLE timer = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer) {
            timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        }
        HANDLE stop_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!timer || !stop_ev) {
            if (err_out) *err_out = "Failed to create Windows waitable timer / stop event";
            if (timer) CloseHandle(timer);
            if (stop_ev) CloseHandle(stop_ev);
            return false;
        }
        timer_handle_ = timer;
        stop_event_handle_ = stop_ev;
        worker_thread_ = std::thread(&AudioEngine::WorkerThreadMain, this);
#else
        timer_fd_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
        stop_event_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (timer_fd_ < 0 || stop_event_fd_ < 0) {
            if (err_out) *err_out = "Failed to create timerfd/eventfd";
            if (timer_fd_ >= 0) { close(timer_fd_); timer_fd_ = -1; }
            if (stop_event_fd_ >= 0) { close(stop_event_fd_); stop_event_fd_ = -1; }
            return false;
        }

        itimerspec its{};
        its.it_interval.tv_sec = 0;
        its.it_interval.tv_nsec = static_cast<long>(kTickIntervalMs) * 1000000L;
        its.it_value = its.it_interval;
        if (timerfd_settime(timer_fd_, 0, &its, nullptr) != 0) {
            if (err_out) *err_out = "timerfd_settime failed";
            close(timer_fd_); timer_fd_ = -1;
            close(stop_event_fd_); stop_event_fd_ = -1;
            return false;
        }

        worker_thread_ = std::thread(&AudioEngine::WorkerThreadMain, this);
#endif
    }

    initialized_.store(true, std::memory_order_release);
    return true;
}

void AudioEngine::Shutdown() {
    if (!initialized_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    running_.store(false, std::memory_order_release);
    stop_worker_.store(true, std::memory_order_release);

#ifdef _WIN32
    if (stop_event_handle_) {
        SetEvent(static_cast<HANDLE>(stop_event_handle_));
    }

    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }

    if (timer_handle_) {
        CloseHandle(static_cast<HANDLE>(timer_handle_));
        timer_handle_ = nullptr;
    }
    if (stop_event_handle_) {
        CloseHandle(static_cast<HANDLE>(stop_event_handle_));
        stop_event_handle_ = nullptr;
    }
#else
    if (stop_event_fd_ >= 0) {
        const uint64_t wake = 1;
        const ssize_t ignored = write(stop_event_fd_, &wake, sizeof(wake));
        (void)ignored;
    }

    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }

    if (timer_fd_ >= 0) {
        close(timer_fd_);
        timer_fd_ = -1;
    }
    if (stop_event_fd_ >= 0) {
        close(stop_event_fd_);
        stop_event_fd_ = -1;
    }
#endif

    QueuedVoiceMsg item{};
    while (send_queue_.TryPop(item)) {
        if (item.cmsg && transport_) {
            transport_->DestroyVoiceMessage(item.cmsg);
        }
    }

    for (auto& slot : encoders_) {
        std::lock_guard<std::mutex> lock(slot.mutex);
        if (slot.handle) {
            opus_encoder_destroy(slot.handle);
            slot.handle = nullptr;
            slot.applied_application = -1;
            slot.applied_complexity = -1;
            slot.pending_reset.store(0, std::memory_order_relaxed);
        }
    }

    {
        std::lock_guard<std::mutex> lock(channels_mutex_);
        channels_vec_.clear();
        channels_by_handle_.clear();
        channel_handles_by_id_.clear();
    }
    channels_scratch_.clear();
    active_snaps_.clear();
    unpaused_refs_.clear();

    {
        std::lock_guard<std::mutex> lock(sources_mutex_);
        sources_.clear();
    }

    transport_ = nullptr;
}

void AudioEngine::WorkerThreadMain() {
#ifdef _WIN32
    HANDLE handles[2] = {
        static_cast<HANDLE>(timer_handle_),
        static_cast<HANDLE>(stop_event_handle_),
    };
    const auto period = std::chrono::milliseconds(kTickIntervalMs);
    auto next_tick = std::chrono::steady_clock::now() + period;

    while (!stop_worker_.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();
        if (next_tick > now) {
            const auto rem_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(next_tick - now).count();
            LARGE_INTEGER due{};
            const int64_t ticks_100ns = rem_ns / 100;
            due.QuadPart = -(ticks_100ns > 1 ? ticks_100ns : 1);
            if (!SetWaitableTimer(handles[0], &due, 0, nullptr, nullptr, FALSE)) {
                break;
            }
            const DWORD w = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (w == WAIT_OBJECT_0 + 1 || w == WAIT_FAILED) {
                break;
            }
        }

        if (stop_worker_.load(std::memory_order_acquire)) {
            break;
        }

        const auto after_wait = std::chrono::steady_clock::now();
        next_tick += period;
        if (next_tick + period < after_wait) {
            next_tick = after_wait + period;
        }

        if (running_.load(std::memory_order_acquire)) {
            ProcessTick();
        }
    }
#else
    pollfd fds[2]{};
    fds[0].fd = timer_fd_;
    fds[0].events = POLLIN;
    fds[1].fd = stop_event_fd_;
    fds[1].events = POLLIN;

    while (!stop_worker_.load(std::memory_order_acquire)) {
        const int rc = poll(fds, 2, -1);
        if (rc < 0) {
            continue;
        }
        if (fds[1].revents & POLLIN) {
            uint64_t dummy = 0;
            const ssize_t ignored = read(stop_event_fd_, &dummy, sizeof(dummy));
            (void)ignored;
            break;
        }
        if (fds[0].revents & POLLIN) {
            uint64_t expirations = 0;
            const ssize_t n = read(timer_fd_, &expirations, sizeof(expirations));
            if (n == static_cast<ssize_t>(sizeof(expirations)) && expirations > 0) {
                if (running_.load(std::memory_order_acquire)) {
                    ProcessTick();
                }
            }
        }
    }
#endif
}

bool AudioEngine::SetOpusComplexity(int32_t complexity) {
    if (complexity < 0 || complexity > 10) {
        return false;
    }
    complexity_.store(complexity, std::memory_order_release);
    return true;
}

bool AudioEngine::SetOpusApplication(int32_t application) {
    if (application != OPUS_APPLICATION_VOIP &&
        application != OPUS_APPLICATION_AUDIO &&
        application != OPUS_APPLICATION_RESTRICTED_LOWDELAY)
    {
        return false;
    }
    application_.store(application, std::memory_order_release);
    return true;
}

void AudioEngine::OpusReset(int32_t slot) noexcept {
    if (slot == -1) {
        pending_reset_mask_.store(~0ull, std::memory_order_release);
        for (auto& enc : encoders_) {
            enc.pending_reset.store(1, std::memory_order_release);
        }
        return;
    }
    if (static_cast<uint32_t>(slot) < static_cast<uint32_t>(kMaxPlayers)) {
        pending_reset_mask_.fetch_or(1ull << slot, std::memory_order_release);
        encoders_[slot].pending_reset.store(1, std::memory_order_release);
    }
}

void AudioEngine::SetPlayerOnline(int32_t slot, bool online) noexcept {
    if (static_cast<uint32_t>(slot) >= static_cast<uint32_t>(kMaxPlayers)) {
        return;
    }
    const uint64_t bit = 1ull << slot;
    if (online) {
        online_mask_.fetch_or(bit, std::memory_order_release);
    } else {
        online_mask_.fetch_and(~bit, std::memory_order_release);
    }
}

audio_source_handle AudioEngine::CreateSourceFloats(const float* samples, uint32_t sample_count) {
    auto src = NativeAudioSource::FromFloats(samples, sample_count);
    if (!src) return AUDIO_INVALID_HANDLE;
    std::lock_guard<std::mutex> lock(sources_mutex_);
    const audio_source_handle h = next_source_handle_++;
    sources_.emplace(h, std::move(src));
    return h;
}

audio_source_handle AudioEngine::CreateSourceBytes(const uint8_t* bytes, uint32_t byte_count) {
    auto src = NativeAudioSource::FromBytes(bytes, byte_count);
    if (!src) return AUDIO_INVALID_HANDLE;
    std::lock_guard<std::mutex> lock(sources_mutex_);
    const audio_source_handle h = next_source_handle_++;
    sources_.emplace(h, std::move(src));
    return h;
}

void AudioEngine::DestroySource(audio_source_handle handle) {
    if (handle == AUDIO_INVALID_HANDLE) return;
    std::lock_guard<std::mutex> lock(sources_mutex_);
    sources_.erase(handle);
}

int32_t AudioEngine::GetSourceFrameCount(audio_source_handle handle) const {
    auto src = FindSource(handle);
    return src ? src->frame_count : 0;
}

std::shared_ptr<const NativeAudioSource> AudioEngine::FindSource(audio_source_handle h) const {
    if (h == AUDIO_INVALID_HANDLE) return nullptr;
    std::lock_guard<std::mutex> lock(sources_mutex_);
    auto it = sources_.find(h);
    return it != sources_.end() ? it->second : nullptr;
}

std::shared_ptr<NativeAudioChannel> AudioEngine::FindChannel(audio_channel_handle h) const {
    if (h == AUDIO_INVALID_HANDLE) return nullptr;
    std::lock_guard<std::mutex> lock(channels_mutex_);
    auto it = channels_by_handle_.find(h);
    return it != channels_by_handle_.end() ? it->second : nullptr;
}

audio_channel_handle AudioEngine::UseChannel(const char* id) {
    if (!id || id[0] == '\0') return AUDIO_INVALID_HANDLE;
    std::string key(id);
    std::lock_guard<std::mutex> lock(channels_mutex_);
    auto it = channel_handles_by_id_.find(key);
    if (it != channel_handles_by_id_.end()) {
        return it->second;
    }
    const audio_channel_handle h = next_channel_handle_++;
    auto ch = std::make_shared<NativeAudioChannel>(key);
    channels_vec_.push_back(ch);
    channels_by_handle_.emplace(h, std::move(ch));
    channel_handles_by_id_.emplace(std::move(key), h);
    return h;
}

bool AudioEngine::ChannelSetSource(audio_channel_handle ch_h, audio_source_handle src_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    auto src = (src_h == AUDIO_INVALID_HANDLE) ? nullptr : FindSource(src_h);
    ch->SetSource(std::move(src));
    return true;
}

bool AudioEngine::ChannelPlay(audio_channel_handle ch_h, int32_t slot) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->Play(slot);
    return true;
}

bool AudioEngine::ChannelPlayAll(audio_channel_handle ch_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->PlayAll();
    return true;
}

bool AudioEngine::ChannelStop(audio_channel_handle ch_h, int32_t slot) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->Stop(slot);
    return true;
}

bool AudioEngine::ChannelStopAll(audio_channel_handle ch_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->StopAll();
    return true;
}

bool AudioEngine::ChannelPause(audio_channel_handle ch_h, int32_t slot) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->Pause(slot);
    return true;
}

bool AudioEngine::ChannelPauseAll(audio_channel_handle ch_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->PauseAll();
    return true;
}

bool AudioEngine::ChannelResume(audio_channel_handle ch_h, int32_t slot) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->Resume(slot);
    return true;
}

bool AudioEngine::ChannelResumeAll(audio_channel_handle ch_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->ResumeAll();
    return true;
}

bool AudioEngine::ChannelReset(audio_channel_handle ch_h, int32_t slot) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->Reset(slot);
    return true;
}

bool AudioEngine::ChannelResetAll(audio_channel_handle ch_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->ResetAll();
    return true;
}

bool AudioEngine::ChannelSetVolume(audio_channel_handle ch_h, int32_t slot, float vol) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->SetVolume(slot, vol);
    return true;
}

bool AudioEngine::ChannelSetVolumeAll(audio_channel_handle ch_h, float vol) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->SetVolumeAll(vol);
    return true;
}

float AudioEngine::ChannelGetVolume(audio_channel_handle ch_h, int32_t slot) const {
    auto ch = FindChannel(ch_h);
    return ch ? ch->GetVolume(slot) : 0.0f;
}

bool AudioEngine::ChannelMute(audio_channel_handle ch_h, int32_t slot) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->Mute(slot);
    return true;
}

bool AudioEngine::ChannelUnmute(audio_channel_handle ch_h, int32_t slot) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->Unmute(slot);
    return true;
}

bool AudioEngine::ChannelMuteAll(audio_channel_handle ch_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->MuteAll();
    return true;
}

bool AudioEngine::ChannelUnmuteAll(audio_channel_handle ch_h) {
    auto ch = FindChannel(ch_h);
    if (!ch) return false;
    ch->UnmuteAll();
    return true;
}

bool AudioEngine::HasAnyWorkFast() const noexcept {
    std::lock_guard<std::mutex> lock(channels_mutex_);
    for (const auto& ch : channels_vec_) {
        if (ch->HasPotentialWork()) {
            return true;
        }
    }
    return false;
}

OpusEncoder* AudioEngine::GetOrCreateEncoderLocked(OpusEncoderSlot& slot) noexcept {
    const int32_t desired_app = application_.load(std::memory_order_acquire);
    const int32_t desired_c = complexity_.load(std::memory_order_acquire);

    if (slot.handle && slot.applied_application != desired_app) {
        opus_encoder_destroy(slot.handle);
        slot.handle = nullptr;
        slot.applied_application = -1;
        slot.applied_complexity = -1;
        slot.pending_reset.store(0, std::memory_order_relaxed);
    }

    if (!slot.handle) {
        int err = OPUS_OK;
        slot.handle = opus_encoder_create(
            AUDIO_NATIVE_SAMPLE_RATE,
            AUDIO_NATIVE_CHANNELS,
            desired_app,
            &err);
        if (!slot.handle || err != OPUS_OK) {
            if (slot.handle) {
                opus_encoder_destroy(slot.handle);
                slot.handle = nullptr;
            }
            return nullptr;
        }
        slot.applied_application = desired_app;
        slot.applied_complexity = -1;
        slot.pending_reset.store(0, std::memory_order_relaxed);
    }

    if (slot.applied_complexity != desired_c) {
        opus_encoder_ctl(slot.handle, OPUS_SET_COMPLEXITY(static_cast<int>(desired_c)));
        slot.applied_complexity = desired_c;
    }

    if (slot.pending_reset.load(std::memory_order_relaxed) != 0 &&
        slot.pending_reset.exchange(0, std::memory_order_acq_rel) != 0)
    {
        opus_encoder_ctl(slot.handle, OPUS_RESET_STATE);
    }

    return slot.handle;
}

void AudioEngine::ProcessTick() {
    if (!initialized_.load(std::memory_order_acquire) || !transport_) {
        return;
    }

    if (!HasAnyWorkFast()) {
        return;
    }

    channels_scratch_.clear();
    {
        std::lock_guard<std::mutex> lock(channels_mutex_);
        channels_scratch_.assign(channels_vec_.begin(), channels_vec_.end());
    }

    const size_t ch_len = channels_scratch_.size();
    if (ch_len == 0) {
        return;
    }

    if (snap_cursors_.size() < ch_len * kMaxPlayers) {
        snap_cursors_.resize(ch_len * kMaxPlayers, 0);
        snap_volumes_.resize(ch_len * kMaxPlayers, 1.0f);
    }

    const uint64_t online_mask = GetOnlineMask();
    active_snaps_.clear();
    unpaused_refs_.clear();
    uint64_t channel_resets = 0;

    bool all_uniform = true;
    uint64_t union_audible_mask = 0;
    uint64_t first_audible_mask = 0;
    bool same_audible_mask = true;

    for (size_t i = 0; i < ch_len; ++i) {
        auto& ch = channels_scratch_[i];
        channel_resets |= ch->ConsumePendingResetMask();

        ChannelSnapshot snap{};
        bool has_audible = false;
        const int32_t base_off = static_cast<int32_t>(active_snaps_.size()) * kMaxPlayers;
        if (!ch->SnapshotForTick(online_mask, snap_cursors_.data(), snap_volumes_.data(), base_off, snap, has_audible)) {
            continue;
        }

        unpaused_refs_.push_back(UnpausedRef{ch, snap.frame_count, snap.epoch});
        if (!has_audible) {
            continue;
        }

        if (!snap.is_uniform) {
            all_uniform = false;
        }
        if (active_snaps_.empty()) {
            first_audible_mask = snap.audible_mask;
        } else if (snap.audible_mask != first_audible_mask) {
            same_audible_mask = false;
        }
        union_audible_mask |= snap.audible_mask;
        active_snaps_.push_back(std::move(snap));
    }

    if (channel_resets != 0) {
        pending_reset_mask_.fetch_or(channel_resets, std::memory_order_release);
    }

    if (active_snaps_.empty() || union_audible_mask == 0) {
        for (auto& ref : unpaused_refs_) {
            ref.channel->AdvanceFrames(kMaxPackets, ref.frame_count, ref.epoch);
        }
        return;
    }

    ++tick_counter_;
    active_count_ = static_cast<int>(active_snaps_.size());

    int group_count = 0;
    if (all_uniform && same_audible_mask) {
        group_count = 1;
        group_work_[0] = GroupWorkItem{
            .member_mask = first_audible_mask,
            .rep_slot = std::countr_zero(first_audible_mask),
            .encoder_id = 0,
        };
    } else {
        group_count = BuildGroups(active_count_, union_audible_mask);
    }

    AssignEncoders(group_count);

    if (group_count < kParallelGroupThreshold) {
        for (int g = 0; g < group_count; ++g) {
            EncodeGroup(g);
        }
    } else {
        work_pool_.Run(group_count, &AudioEngine::EncodeGroupTrampoline, this);
    }

    const uint32_t section = ++section_number_;
    uint64_t msgs_built = 0;
    uint64_t frames_encoded = 0;
    uint64_t opus_bytes = 0;

    for (int g = 0; g < group_count; ++g) {
        const EncodedGroupResult& res = group_results_[g];
        if (res.packet_count <= 0) {
            continue;
        }

        const uint32_t total_bytes = res.offsets[res.packet_count - 1];
        frames_encoded += static_cast<uint64_t>(res.packet_count);
        opus_bytes += total_bytes;

        void* cmsg = nullptr;
        void* proto = nullptr;
        if (!transport_->AllocateVoiceMessage(cmsg, proto) || !cmsg || !proto) {
            continue;
        }

        if (!PopulateVoiceDataProto(
                proto,
                section,
                group_opus_bufs_[res.buffer_index],
                total_bytes,
                res.offsets,
                static_cast<uint32_t>(res.packet_count)))
        {
            transport_->DestroyVoiceMessage(cmsg);
            continue;
        }

        if (!send_queue_.TryPush(QueuedVoiceMsg{cmsg, res.recipients_mask})) {
            transport_->DestroyVoiceMessage(cmsg);
            continue;
        }
        ++msgs_built;
    }

    for (auto& ref : unpaused_refs_) {
        ref.channel->AdvanceFrames(kMaxPackets, ref.frame_count, ref.epoch);
    }

    audio_ticks_.fetch_add(1, std::memory_order_relaxed);
    voice_msgs_built_.fetch_add(msgs_built, std::memory_order_relaxed);
    opus_frames_encoded_.fetch_add(frames_encoded, std::memory_order_relaxed);
    total_opus_bytes_.fetch_add(opus_bytes, std::memory_order_relaxed);
}

int AudioEngine::BuildGroups(int active_count, uint64_t union_audible_mask) {
    int table[128];
    std::fill(std::begin(table), std::end(table), -1);
    uint64_t group_hashes[kMaxPlayers]{};

    int group_count = 0;
    uint64_t m = union_audible_mask;

    while (m != 0) {
        const int slot = std::countr_zero(m);
        m &= m - 1;
        const uint64_t slot_bit = 1ull << slot;

        uint64_t hash = 0xCBF29CE484222325ull;
        for (int c = 0; c < active_count; ++c) {
            const ChannelSnapshot& ch = active_snaps_[c];
            if ((ch.audible_mask & slot_bit) == 0) continue;

            int32_t cursor = 0;
            uint32_t vol_bits = 0;
            if (ch.is_uniform) {
                cursor = ch.uniform_cursor;
                vol_bits = NormalizeFloatBits(ch.uniform_volume);
            } else {
                const int idx = ch.snapshot_offset + slot;
                cursor = snap_cursors_[idx];
                vol_bits = NormalizeFloatBits(snap_volumes_[idx]);
            }

            const uint64_t entry =
                (static_cast<uint64_t>(static_cast<uint32_t>(c)) << 48) ^
                (static_cast<uint64_t>(static_cast<uint32_t>(cursor)) << 16) ^
                static_cast<uint64_t>(vol_bits);
            hash ^= entry;
            hash *= 0x100000001B3ull;
        }

        hash ^= hash >> 33;
        int bucket = static_cast<int>(hash & 127u);

        int matched_group = -1;
        for (;;) {
            const int g = table[bucket];
            if (g == -1) break;
            if (group_hashes[g] == hash && AreSlotsEqual(active_count, group_work_[g].rep_slot, slot)) {
                matched_group = g;
                break;
            }
            bucket = (bucket + 1) & 127;
        }

        if (matched_group >= 0) {
            group_work_[matched_group].member_mask |= slot_bit;
        } else {
            const int g = group_count++;
            table[bucket] = g;
            group_hashes[g] = hash;
            group_work_[g] = GroupWorkItem{
                .member_mask = slot_bit,
                .rep_slot = slot,
                .encoder_id = 0,
            };
        }
    }

    return group_count;
}

bool AudioEngine::AreSlotsEqual(int active_count, int slot_a, int slot_b) const noexcept {
    const uint64_t bit_a = 1ull << slot_a;
    const uint64_t bit_b = 1ull << slot_b;
    for (int c = 0; c < active_count; ++c) {
        const ChannelSnapshot& ch = active_snaps_[c];
        const bool in_a = (ch.audible_mask & bit_a) != 0;
        const bool in_b = (ch.audible_mask & bit_b) != 0;
        if (in_a != in_b) return false;
        if (!in_a || ch.is_uniform) continue;

        const int off = ch.snapshot_offset;
        if (snap_cursors_[off + slot_a] != snap_cursors_[off + slot_b]) return false;
        if (NormalizeFloatBits(snap_volumes_[off + slot_a]) != NormalizeFloatBits(snap_volumes_[off + slot_b])) {
            return false;
        }
    }
    return true;
}

void AudioEngine::AssignEncoders(int group_count) {
    if (group_count <= 0 || group_count > kMaxPlayers) {
        return;
    }
    const uint64_t pending_resets = pending_reset_mask_.exchange(0ull, std::memory_order_acq_rel);
    const uint64_t prev_tick = tick_counter_ - 1;

    if (group_count == 1) {
        GroupWorkItem& w = group_work_[0];
        int enc_id = slot_last_encoder_[w.rep_slot];
        const bool continuous =
            static_cast<uint32_t>(enc_id) < static_cast<uint32_t>(kMaxPlayers) &&
            encoder_last_tick_[enc_id] == prev_tick;
        if (static_cast<uint32_t>(enc_id) >= static_cast<uint32_t>(kMaxPlayers)) {
            enc_id = w.rep_slot;
        }

        w.encoder_id = enc_id;
        if (!continuous || (w.member_mask & pending_resets) != 0) {
            encoders_[enc_id].pending_reset.store(1, std::memory_order_release);
        }

        encoder_last_tick_[enc_id] = tick_counter_;
        uint64_t m = w.member_mask;
        if (m == ~0ull) {
            std::fill(std::begin(slot_last_encoder_), std::end(slot_last_encoder_), enc_id);
        } else {
            while (m != 0) {
                const int slot = std::countr_zero(m);
                m &= m - 1;
                slot_last_encoder_[slot] = enc_id;
            }
        }
        return;
    }

    int best_group_for_enc[kMaxPlayers];
    int best_pop_for_enc[kMaxPlayers]{};
    std::fill(std::begin(best_group_for_enc), std::end(best_group_for_enc), -1);

    for (int g = 0; g < group_count; ++g) {
        const int pref = slot_last_encoder_[group_work_[g].rep_slot];
        if (static_cast<uint32_t>(pref) < static_cast<uint32_t>(kMaxPlayers) &&
            encoder_last_tick_[pref] == prev_tick)
        {
            const int pop = std::popcount(group_work_[g].member_mask);
            if (pop > best_pop_for_enc[pref]) {
                best_pop_for_enc[pref] = pop;
                best_group_for_enc[pref] = g;
            }
        }
    }

    uint64_t claimed = 0;
    int assigned[kMaxPlayers];
    std::fill(std::begin(assigned), std::begin(assigned) + group_count, -1);

    for (int g = 0; g < group_count; ++g) {
        const int pref = slot_last_encoder_[group_work_[g].rep_slot];
        if (static_cast<uint32_t>(pref) < static_cast<uint32_t>(kMaxPlayers) &&
            best_group_for_enc[pref] == g)
        {
            assigned[g] = pref;
            claimed |= (1ull << pref);
        }
    }

    for (int g = 0; g < group_count; ++g) {
        GroupWorkItem& w = group_work_[g];
        int enc_id = assigned[g];
        const bool continuous = enc_id >= 0;

        if (!continuous) {
            const int rep = w.rep_slot;
            if ((claimed & (1ull << rep)) == 0) {
                enc_id = rep;
            } else {
                enc_id = std::countr_zero(~claimed);
            }
            claimed |= (1ull << enc_id);
        }

        w.encoder_id = enc_id;
        if (!continuous || (w.member_mask & pending_resets) != 0) {
            encoders_[enc_id].pending_reset.store(1, std::memory_order_release);
        }

        encoder_last_tick_[enc_id] = tick_counter_;
        uint64_t m = w.member_mask;
        while (m != 0) {
            const int slot = std::countr_zero(m);
            m &= m - 1;
            slot_last_encoder_[slot] = enc_id;
        }
    }
}

void AudioEngine::EncodeGroupTrampoline(void* ctx, int g) noexcept {
    static_cast<AudioEngine*>(ctx)->EncodeGroup(g);
}

void AudioEngine::EncodeGroup(int g) noexcept {
    const GroupWorkItem& work = group_work_[g];
    const int rep = work.rep_slot;
    const uint64_t rep_bit = 1ull << rep;
    const int active_count = active_count_;

    OpusEncoderSlot& enc_slot = encoders_[work.encoder_id];
    std::lock_guard<std::mutex> enc_lock(enc_slot.mutex);
    OpusEncoder* enc = GetOrCreateEncoderLocked(enc_slot);
    if (!enc) {
        group_results_[g] = EncodedGroupResult{};
        return;
    }

    uint8_t* out_buf = group_opus_bufs_[g];
    float* mix_buf = group_mix_bufs_[g];

    EncodedGroupResult res{};
    res.recipients_mask = work.member_mask;
    res.buffer_index = g;
    res.packet_count = 0;

    uint32_t offset = 0;

    for (int j = 0; j < kMaxPackets; ++j) {
        const float* first_frame = nullptr;
        float first_vol = 0.0f;
        int mixed_count = 0;

        for (int c = 0; c < active_count; ++c) {
            const ChannelSnapshot& ch = active_snaps_[c];
            if ((ch.audible_mask & rep_bit) == 0) continue;

            int32_t cursor = 0;
            float vol = 0.0f;
            if (ch.is_uniform) {
                cursor = ch.uniform_cursor + j;
                vol = ch.uniform_volume;
            } else {
                const int idx = ch.snapshot_offset + rep;
                cursor = snap_cursors_[idx] + j;
                vol = snap_volumes_[idx];
            }

            if (static_cast<uint32_t>(cursor) >= static_cast<uint32_t>(ch.frame_count)) {
                continue;
            }

            const float* frame = ch.source->samples.data() + static_cast<size_t>(cursor) * kFrameSize;
            if (mixed_count == 0) {
                first_frame = frame;
                first_vol = vol;
                mixed_count = 1;
            } else if (mixed_count == 1) {
                MixTwoScaled(mix_buf, kFrameSize, first_frame, first_vol, frame, vol);
                mixed_count = 2;
            } else {
                MixAdd(mix_buf, kFrameSize, frame, kFrameSize, vol);
                ++mixed_count;
            }
        }

        if (mixed_count == 0) {
            break;
        }

        const float* pcm = nullptr;
        if (mixed_count == 1) {
            if (first_vol == 1.0f) {
                pcm = first_frame;
            } else {
                CopyScaled(mix_buf, kFrameSize, first_frame, kFrameSize, first_vol);
                pcm = mix_buf;
            }
        } else {
            pcm = mix_buf;
        }

        const int32_t remaining = kGroupBufferBytes - static_cast<int32_t>(offset);
        if (remaining <= 0) {
            break;
        }

        const opus_int32 encoded_len = opus_encode_float(
            enc, pcm, kFrameSize, out_buf + offset, remaining);
        if (encoded_len <= 0) {
            break;
        }

        offset += static_cast<uint32_t>(encoded_len);
        res.offsets[res.packet_count] = offset;
        ++res.packet_count;
    }

    group_results_[g] = res;
}

void AudioEngine::OnGameFrameDrain() noexcept {
    uint64_t sent = 0;
    if (!send_queue_.IsEmpty()) {
        QueuedVoiceMsg item{};
        while (send_queue_.TryPop(item)) {
            if (item.cmsg && transport_) {
                transport_->SendAndDestroyVoiceMessage(item.cmsg, item.recipients_mask);
                ++sent;
            }
        }
    }
    main_ticks_.fetch_add(1, std::memory_order_relaxed);
    if (sent > 0) {
        voice_msgs_sent_.fetch_add(sent, std::memory_order_relaxed);
    }
}

void AudioEngine::GetStats(audio_native_stats& out) const noexcept {
    out.audio_ticks = audio_ticks_.load(std::memory_order_relaxed);
    out.main_ticks = main_ticks_.load(std::memory_order_relaxed);
    out.voice_msgs_built = voice_msgs_built_.load(std::memory_order_relaxed);
    out.voice_msgs_sent = voice_msgs_sent_.load(std::memory_order_relaxed);
    out.opus_frames_encoded = opus_frames_encoded_.load(std::memory_order_relaxed);
    out.total_opus_bytes = total_opus_bytes_.load(std::memory_order_relaxed);
    out.online_mask = GetOnlineMask();
    out.opus_complexity = GetOpusComplexity();
    out.opus_application = GetOpusApplication();
    out.mixer_isa = static_cast<int32_t>(GetMixerDispatch().isa);
}

} // namespace audio_ext
