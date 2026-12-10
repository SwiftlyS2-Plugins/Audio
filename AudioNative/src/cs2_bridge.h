#pragma once

#include "audio_engine.h"
#include "audio_native_api.h"

#include <swiftlys2/sw_extension.h>

#include <atomic>
#include <cstdint>

class INetworkMessages;
struct NetMessageInfo_t;
class IGameEventSystem;
class IVEngineServer2;

namespace audio_ext {

class Cs2Bridge final : public IVoiceTransport {
public:
    Cs2Bridge() = default;
    ~Cs2Bridge() override;

    Cs2Bridge(const Cs2Bridge&) = delete;
    Cs2Bridge& operator=(const Cs2Bridge&) = delete;

    bool Initialize(const sw_memory_00001* memory, const sw_shared_00001* shared);
    void Shutdown();

    AudioEngine& Engine() noexcept { return engine_; }
    static Cs2Bridge* Instance() noexcept { return s_instance_; }

    // IVoiceTransport
    bool AllocateVoiceMessage(void*& out_cmsg, void*& out_proto) noexcept override;
    void SendAndDestroyVoiceMessage(void* cmsg, uint64_t recipients_mask) noexcept override;
    void DestroyVoiceMessage(void* cmsg) noexcept override;

private:
    NetMessageInfo_t* GetVoiceMetaCached() noexcept;
    void SeedOnlinePlayersFromEngine() noexcept;
    bool InstallVtableHooks();
    void RemoveVtableHooks();

    // Vtable hook callbacks
    static void Hook_GameFrame(void* this_ptr, bool simulate, bool first, bool last);
    static void Hook_OnClientConnected(
        void* this_ptr, int32_t slot, const char* name, uint64_t xuid,
        const char* netid, const char* addr, bool fake);
    static void Hook_ClientPutInServer(
        void* this_ptr, int32_t slot, const char* name, int32_t type, uint64_t xuid);
    static void Hook_ClientDisconnect(
        void* this_ptr, int32_t slot, int32_t reason, const char* name,
        uint64_t xuid, const char* netid);

    static Cs2Bridge* s_instance_;

    const sw_memory_00001* memory_ = nullptr;
    const sw_shared_00001* shared_ = nullptr;
    bool shared_registered_ = false;

    INetworkMessages* net_messages_ = nullptr;
    IGameEventSystem* game_event_system_ = nullptr;
    IVEngineServer2* engine_server_ = nullptr;

    std::atomic<NetMessageInfo_t*> voice_meta_cache_{nullptr};

    sw_hook_handle game_frame_hook_ = nullptr;
    void* game_frame_orig_ = nullptr;

    sw_hook_handle client_connected_hook_ = nullptr;
    void* client_connected_orig_ = nullptr;

    sw_hook_handle client_put_in_server_hook_ = nullptr;
    void* client_put_in_server_orig_ = nullptr;

    sw_hook_handle client_disconnect_hook_ = nullptr;
    void* client_disconnect_orig_ = nullptr;

    AudioEngine engine_;
};

const audio_native_api_v1* GetSharedApiTable() noexcept;

} // namespace audio_ext
