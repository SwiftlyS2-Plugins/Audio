#include "cs2_bridge.h"
#include "config_loader.h"
#include "voice_proto.h"

#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>

namespace audio_ext {

namespace {

std::string ResolveConfigPath() {
    Dl_info dli{};
    if (dladdr(reinterpret_cast<const void*>(&ResolveConfigPath), &dli) == 0 || !dli.dli_fname) {
        return {};
    }
    std::string path(dli.dli_fname);
    const size_t slash1 = path.find_last_of('/');
    if (slash1 == std::string::npos) return {};
    std::string dir = path.substr(0, slash1);
    const size_t slash2 = dir.find_last_of('/');
    if (slash2 != std::string::npos && dir.substr(slash2 + 1) == "backends") {
        return dir.substr(0, slash2) + "/audio_native.json";
    }
    return dir + "/audio_native.json";
}

// --- Shared C ABI forwarding functions ---
int32_t Api_SetRunning(int32_t running) {
    auto* b = Cs2Bridge::Instance();
    if (!b) return -1;
    b->Engine().SetRunning(running != 0);
    return 0;
}
int32_t Api_SetOpusComplexity(int32_t c) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().SetOpusComplexity(c)) ? 0 : -1;
}
int32_t Api_GetOpusComplexity() {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().GetOpusComplexity() : -1;
}
void Api_OpusReset(int32_t slot) {
    if (auto* b = Cs2Bridge::Instance()) b->Engine().OpusReset(slot);
}
audio_source_handle Api_CreateSourceF32(const float* samples, uint32_t sample_count) {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().CreateSourceFloats(samples, sample_count) : AUDIO_INVALID_HANDLE;
}
audio_source_handle Api_CreateSourcePcmBytes(const uint8_t* pcm_bytes, uint32_t byte_count) {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().CreateSourceBytes(pcm_bytes, byte_count) : AUDIO_INVALID_HANDLE;
}
audio_source_handle Api_CreateSourceFromFile(const char* path) {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().CreateSourceFromFile(path) : AUDIO_INVALID_HANDLE;
}
void Api_DestroySource(audio_source_handle source) {
    if (auto* b = Cs2Bridge::Instance()) b->Engine().DestroySource(source);
}
int32_t Api_GetSourceFrameCount(audio_source_handle source) {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().GetSourceFrameCount(source) : 0;
}
audio_channel_handle Api_UseChannel(const char* id) {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().UseChannel(id) : AUDIO_INVALID_HANDLE;
}
int32_t Api_ChannelSetSource(audio_channel_handle ch, audio_source_handle src) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelSetSource(ch, src)) ? 0 : -1;
}
int32_t Api_ChannelPlay(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelPlay(ch, slot)) ? 0 : -1;
}
int32_t Api_ChannelPlayAll(audio_channel_handle ch) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelPlayAll(ch)) ? 0 : -1;
}
int32_t Api_ChannelStop(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelStop(ch, slot)) ? 0 : -1;
}
int32_t Api_ChannelStopAll(audio_channel_handle ch) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelStopAll(ch)) ? 0 : -1;
}
int32_t Api_ChannelPause(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelPause(ch, slot)) ? 0 : -1;
}
int32_t Api_ChannelPauseAll(audio_channel_handle ch) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelPauseAll(ch)) ? 0 : -1;
}
int32_t Api_ChannelResume(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelResume(ch, slot)) ? 0 : -1;
}
int32_t Api_ChannelResumeAll(audio_channel_handle ch) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelResumeAll(ch)) ? 0 : -1;
}
int32_t Api_ChannelReset(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelReset(ch, slot)) ? 0 : -1;
}
int32_t Api_ChannelResetAll(audio_channel_handle ch) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelResetAll(ch)) ? 0 : -1;
}
int32_t Api_ChannelSetVolume(audio_channel_handle ch, int32_t slot, float vol) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelSetVolume(ch, slot, vol)) ? 0 : -1;
}
int32_t Api_ChannelSetVolumeAll(audio_channel_handle ch, float vol) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelSetVolumeAll(ch, vol)) ? 0 : -1;
}
float Api_ChannelGetVolume(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().ChannelGetVolume(ch, slot) : 0.0f;
}
int32_t Api_ChannelMute(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelMute(ch, slot)) ? 0 : -1;
}
int32_t Api_ChannelUnmute(audio_channel_handle ch, int32_t slot) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelUnmute(ch, slot)) ? 0 : -1;
}
int32_t Api_ChannelMuteAll(audio_channel_handle ch) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelMuteAll(ch)) ? 0 : -1;
}
int32_t Api_ChannelUnmuteAll(audio_channel_handle ch) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().ChannelUnmuteAll(ch)) ? 0 : -1;
}
uint64_t Api_GetOnlineMask() {
    auto* b = Cs2Bridge::Instance();
    return b ? b->Engine().GetEffectiveOnlineMask() : 0;
}
void Api_SetOnlineMaskOverride(int32_t enabled, uint64_t mask) {
    if (auto* b = Cs2Bridge::Instance()) b->Engine().SetOnlineMaskOverride(enabled != 0, mask);
}
void Api_GetStats(audio_native_stats* out_stats) {
    if (auto* b = Cs2Bridge::Instance(); b && out_stats) b->Engine().GetStats(*out_stats);
}
void Api_ResetStats() {
    if (auto* b = Cs2Bridge::Instance()) b->Engine().ResetStats();
}
int32_t Api_DumpStatsJson(const char* path) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().DumpStatsJson(path)) ? 0 : -1;
}
int32_t Api_BenchLoad(const char* p1, const char* p2) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().BenchLoad(p1, p2)) ? 0 : -1;
}
int32_t Api_BenchStart(const char* w) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().BenchStart(w)) ? 0 : -1;
}
int32_t Api_BenchStop() {
    auto* b = Cs2Bridge::Instance();
    if (!b) return -1;
    b->Engine().BenchStop();
    return 0;
}
int32_t Api_SetMode(int32_t mode) {
    auto* b = Cs2Bridge::Instance();
    if (!b || mode < 0 || mode > 3) return -1;
    b->Engine().SetMode(static_cast<PerfMode>(mode));
    return 0;
}
int32_t Api_SetOpusBackend(int32_t backend) {
    auto* b = Cs2Bridge::Instance();
    if (!b || (backend != 0 && backend != 1)) return -1;
    return b->Engine().SetOpusBackend(static_cast<OpusBackendKind>(backend)) ? 0 : -1;
}
int32_t Api_SetOpusApplication(int32_t app) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().SetOpusApplication(app)) ? 0 : -1;
}
int32_t Api_SetOpusSignal(int32_t sig) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().SetOpusSignal(sig)) ? 0 : -1;
}
int32_t Api_SetOpusPredictionDisabled(int32_t disabled) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().SetOpusPredictionDisabled(disabled != 0)) ? 0 : -1;
}
int32_t Api_SetOpusBitrate(int32_t bitrate_bps) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().SetOpusBitrate(bitrate_bps)) ? 0 : -1;
}
int32_t Api_BenchMode(const char* mode, const char* backend, int32_t bitrate_bps, const char* signal) {
    auto* b = Cs2Bridge::Instance();
    return (b && b->Engine().BenchMode(mode, backend, bitrate_bps, signal)) ? 0 : -1;
}
const char* Api_GetNativeIsaName() {
    return NativeIsaTierName();
}

const audio_native_api_v1 g_shared_api = {
    AUDIO_NATIVE_ABI_VERSION,
    static_cast<uint32_t>(sizeof(audio_native_api_v1)),
    &Api_SetRunning,
    &Api_SetOpusComplexity,
    &Api_GetOpusComplexity,
    &Api_OpusReset,
    &Api_CreateSourceF32,
    &Api_CreateSourcePcmBytes,
    &Api_CreateSourceFromFile,
    &Api_DestroySource,
    &Api_GetSourceFrameCount,
    &Api_UseChannel,
    &Api_ChannelSetSource,
    &Api_ChannelPlay,
    &Api_ChannelPlayAll,
    &Api_ChannelStop,
    &Api_ChannelStopAll,
    &Api_ChannelPause,
    &Api_ChannelPauseAll,
    &Api_ChannelResume,
    &Api_ChannelResumeAll,
    &Api_ChannelReset,
    &Api_ChannelResetAll,
    &Api_ChannelSetVolume,
    &Api_ChannelSetVolumeAll,
    &Api_ChannelGetVolume,
    &Api_ChannelMute,
    &Api_ChannelUnmute,
    &Api_ChannelMuteAll,
    &Api_ChannelUnmuteAll,
    &Api_GetOnlineMask,
    &Api_SetOnlineMaskOverride,
    &Api_GetStats,
    &Api_ResetStats,
    &Api_DumpStatsJson,
    &Api_BenchLoad,
    &Api_BenchStart,
    &Api_BenchStop,
    &Api_SetMode,
    &Api_SetOpusBackend,
    &Api_SetOpusApplication,
    &Api_SetOpusSignal,
    &Api_SetOpusPredictionDisabled,
    &Api_SetOpusBitrate,
    &Api_BenchMode,
    &Api_GetNativeIsaName,
};

} // namespace

Cs2Bridge* Cs2Bridge::s_instance_ = nullptr;

const audio_native_api_v1* GetSharedApiTable() noexcept {
    return &g_shared_api;
}

Cs2Bridge::~Cs2Bridge() {
    Shutdown();
}

bool Cs2Bridge::Initialize(const sw_memory_00001* memory, const sw_shared_00001* shared) {
    if (!memory) {
        return false;
    }

    memory_ = memory;
    shared_ = shared;
    s_instance_ = this;

    void* iface = nullptr;
    if (memory_->get_valve_interface(memory_, "NetworkMessagesVersion001", &iface) != SW_OK || !iface) {
        std::fprintf(stderr, "[audio_native] Failed to get NetworkMessagesVersion001\n");
        Shutdown();
        return false;
    }
    net_messages_ = iface;

    iface = nullptr;
    if (memory_->get_valve_interface(memory_, "GameEventSystemServerV001", &iface) != SW_OK || !iface) {
        std::fprintf(stderr, "[audio_native] Failed to get GameEventSystemServerV001\n");
        Shutdown();
        return false;
    }
    game_event_system_ = iface;

    iface = nullptr;
    if (memory_->get_valve_interface(memory_, "Source2EngineToServer001", &iface) == SW_OK && iface) {
        engine_server_ = iface;
    }

    // Pre-resolve svc_VoiceData (47) metadata on the main thread before starting the worker.
    (void)GetVoiceMetaCached();

    std::string err;
    if (!engine_.Init(this, nullptr, /*start_worker=*/true, &err)) {
        std::fprintf(stderr, "[audio_native] AudioEngine::Init failed: %s\n", err.c_str());
        Shutdown();
        return false;
    }

    // Load optional audio_native.json configuration if present alongside audio_native.so.
    const std::string cfg_path = ResolveConfigPath();
    NativeAudioConfig cfg{};
    if (!cfg_path.empty() && LoadNativeAudioConfig(cfg_path.c_str(), cfg)) {
        engine_.ApplyConfig(cfg);
    }

    SeedOnlinePlayersFromEngine();

    if (!InstallVtableHooks()) {
        std::fprintf(stderr, "[audio_native] Failed to install required vtable hooks\n");
        Shutdown();
        return false;
    }

    if (shared_ && shared_->set_shared_pointer) {
        if (shared_->set_shared_pointer(
                shared_,
                AUDIO_NATIVE_SHARED_KEY,
                const_cast<audio_native_api_v1*>(&g_shared_api)) == SW_OK)
        {
            shared_registered_ = true;
        }
    }

    std::printf(
        "[audio_native] Loaded successfully! tier=%s mixer_isa=%s backend=%s opus=%s (%s) complexity=%d low_delay=%d\n",
        NativeIsaTierName(),
        MixerIsaName(GetMixerDispatch().isa),
        OpusBackendName(engine_.GetOpusBackend()),
        engine_.ActiveOpusApi().version_string.c_str(),
        engine_.ActiveOpusApi().resolved_path.c_str(),
        engine_.GetOpusComplexity(),
        engine_.GetOpusApplication() == kOpusApplicationRestrictedLowdelay ? 1 : 0);
    std::fflush(stdout);
    return true;
}

void Cs2Bridge::Shutdown() {
    if (shared_registered_ && shared_ && shared_->remove_shared_pointer) {
        shared_->remove_shared_pointer(shared_, AUDIO_NATIVE_SHARED_KEY);
        shared_registered_ = false;
    }

    RemoveVtableHooks();
    engine_.Shutdown();

    voice_meta_cache_.store(nullptr, std::memory_order_release);
    net_messages_ = nullptr;
    game_event_system_ = nullptr;
    engine_server_ = nullptr;
    memory_ = nullptr;
    shared_ = nullptr;

    if (s_instance_ == this) {
        s_instance_ = nullptr;
    }
}

valve::INetworkMessageInternal* Cs2Bridge::GetVoiceMetaCached() noexcept {
    valve::INetworkMessageInternal* cached = voice_meta_cache_.load(std::memory_order_acquire);
    if (cached) {
        return cached;
    }
    if (!net_messages_) {
        return nullptr;
    }
    valve::INetworkMessageInternal* resolved = valve::FindNetworkMessageById(net_messages_, kVoiceDataMsgId);
    if (resolved) {
        voice_meta_cache_.store(resolved, std::memory_order_release);
    }
    return resolved;
}

bool Cs2Bridge::AllocateVoiceMessage(void*& out_cmsg, void*& out_proto) noexcept {
    out_cmsg = nullptr;
    out_proto = nullptr;
    valve::INetworkMessageInternal* meta = GetVoiceMetaCached();
    if (!meta) {
        return false;
    }
    valve::CNetMessage* cmsg = valve::AllocateNetMessage(meta);
    if (!cmsg) {
        return false;
    }
    void* proto = valve::NetMessageAsProto(cmsg);
    if (!proto) {
        valve::DeleteNetMessage(cmsg);
        return false;
    }
    out_cmsg = cmsg;
    out_proto = proto;
    return true;
}

void Cs2Bridge::SendAndDestroyVoiceMessage(void* raw_cmsg, uint64_t recipients_mask) noexcept {
    auto* cmsg = static_cast<valve::CNetMessage*>(raw_cmsg);
    if (!cmsg) {
        return;
    }
    valve::INetworkMessageInternal* meta = GetVoiceMetaCached();
    if (meta && game_event_system_ && recipients_mask != 0) {
        valve::FastRecipientFilter filter(recipients_mask);
        valve::PostEventAbstract(game_event_system_, valve::CSplitScreenSlot(-1), false, &filter, meta, cmsg, 0);
    }
    valve::DeleteNetMessage(cmsg);
}

void Cs2Bridge::DestroyVoiceMessage(void* raw_cmsg) noexcept {
    valve::DeleteNetMessage(static_cast<valve::CNetMessage*>(raw_cmsg));
}

void Cs2Bridge::SeedOnlinePlayersFromEngine() noexcept {
    if (!engine_server_) {
        return;
    }
    uint64_t mask = 0;
    for (int i = 0; i < kMaxPlayers; ++i) {
        const uint16_t uid = valve::GetPlayerUserId(engine_server_, i);
        if (uid != 0xFFFFu) {
            mask |= (1ull << i);
        }
    }
    engine_.SetOnlineMask(mask);
}

bool Cs2Bridge::InstallVtableHooks() {
    auto resolve_offset = [this](const char* key, uint32_t fallback) -> uint32_t {
        uint32_t off = 0;
        if (memory_->gamedata_get_offset(memory_, key, &off) == SW_OK) {
            return off;
        }
        return fallback;
    };

    void* server_vtable = nullptr;
    if (memory_->find_vtable(memory_, "server", "CSource2Server", &server_vtable) != SW_OK || !server_vtable) {
        std::fprintf(stderr, "[audio_native] find_vtable(server, CSource2Server) failed\n");
        return false;
    }
    const uint32_t game_frame_off = resolve_offset("CSource2Server::GameFrame", 19u);
    if (memory_->hook_vtable(
            memory_,
            server_vtable,
            game_frame_off,
            reinterpret_cast<void*>(&Cs2Bridge::Hook_GameFrame),
            &game_frame_hook_,
            &game_frame_orig_) != SW_OK)
    {
        std::fprintf(stderr, "[audio_native] hook_vtable(CSource2Server::GameFrame @ %u) failed\n", game_frame_off);
        return false;
    }

    void* clients_vtable = nullptr;
    if (memory_->find_vtable(memory_, "server", "CSource2GameClients", &clients_vtable) == SW_OK && clients_vtable) {
        const uint32_t conn_off = resolve_offset("CSource2GameClients::OnClientConnected", 11u);
        memory_->hook_vtable(
            memory_, clients_vtable, conn_off,
            reinterpret_cast<void*>(&Cs2Bridge::Hook_OnClientConnected),
            &client_connected_hook_, &client_connected_orig_);

        const uint32_t put_off = resolve_offset("CSource2GameClients::ClientPutInServer", 13u);
        memory_->hook_vtable(
            memory_, clients_vtable, put_off,
            reinterpret_cast<void*>(&Cs2Bridge::Hook_ClientPutInServer),
            &client_put_in_server_hook_, &client_put_in_server_orig_);

        const uint32_t disc_off = resolve_offset("CSource2GameClients::ClientDisconnect", 16u);
        memory_->hook_vtable(
            memory_, clients_vtable, disc_off,
            reinterpret_cast<void*>(&Cs2Bridge::Hook_ClientDisconnect),
            &client_disconnect_hook_, &client_disconnect_orig_);
    }

    return true;
}

void Cs2Bridge::RemoveVtableHooks() {
    if (!memory_) {
        return;
    }
    auto unhook = [this](sw_hook_handle& h, void*& orig) {
        if (h) {
            memory_->unhook_vtable(memory_, h);
            h = nullptr;
        }
        orig = nullptr;
    };
    unhook(client_disconnect_hook_, client_disconnect_orig_);
    unhook(client_put_in_server_hook_, client_put_in_server_orig_);
    unhook(client_connected_hook_, client_connected_orig_);
    unhook(game_frame_hook_, game_frame_orig_);
}

void Cs2Bridge::Hook_GameFrame(void* this_ptr, bool simulate, bool first, bool last) {
    auto* self = s_instance_;
    if (self && self->game_frame_orig_) {
        using Fn = void (*)(void*, bool, bool, bool);
        reinterpret_cast<Fn>(self->game_frame_orig_)(this_ptr, simulate, first, last);
    }
    if (self) {
        self->engine_.OnGameFrameDrain();
    }
}

void Cs2Bridge::Hook_OnClientConnected(
    void* this_ptr, int32_t slot, const char* name, uint64_t xuid,
    const char* netid, const char* addr, bool fake)
{
    auto* self = s_instance_;
    if (self && self->client_connected_orig_) {
        using Fn = void (*)(void*, int32_t, const char*, uint64_t, const char*, const char*, bool);
        reinterpret_cast<Fn>(self->client_connected_orig_)(this_ptr, slot, name, xuid, netid, addr, fake);
    }
    if (self && !fake) {
        self->engine_.SetPlayerOnline(slot, true);
    }
}

void Cs2Bridge::Hook_ClientPutInServer(
    void* this_ptr, int32_t slot, const char* name, int32_t type, uint64_t xuid)
{
    auto* self = s_instance_;
    if (self && self->client_put_in_server_orig_) {
        using Fn = void (*)(void*, int32_t, const char*, int32_t, uint64_t);
        reinterpret_cast<Fn>(self->client_put_in_server_orig_)(this_ptr, slot, name, type, xuid);
    }
    if (self && type != 2) {
        self->engine_.SetPlayerOnline(slot, true);
    }
}

void Cs2Bridge::Hook_ClientDisconnect(
    void* this_ptr, int32_t slot, int32_t reason, const char* name,
    uint64_t xuid, const char* netid)
{
    auto* self = s_instance_;
    if (self && self->client_disconnect_orig_) {
        using Fn = void (*)(void*, int32_t, int32_t, const char*, uint64_t, const char*);
        reinterpret_cast<Fn>(self->client_disconnect_orig_)(this_ptr, slot, reason, name, xuid, netid);
    }
    if (self) {
        self->engine_.SetPlayerOnline(slot, false);
    }
}

} // namespace audio_ext
