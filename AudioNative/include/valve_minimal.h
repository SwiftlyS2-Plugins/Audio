#pragma once

// Minimal, zero-external-dependency Source 2 Linux x86-64 ABI interface definitions.
// Vtable slot indices verified against CS2 libengine2.so / libnetworksystem.so / s2sdk.

#include <cstdint>

namespace audio_ext::valve {

enum NetChannelBufType_t : int8_t {
    BUF_DEFAULT = -1,
    BUF_UNRELIABLE = 0,
    BUF_RELIABLE = 1,
    BUF_VOICE = 2,
};

struct CPlayerSlot {
    int32_t m_Data;
    explicit constexpr CPlayerSlot(int32_t slot) noexcept : m_Data(slot) {}
};

struct CSplitScreenSlot {
    int32_t m_Data;
    explicit constexpr CSplitScreenSlot(int32_t slot) noexcept : m_Data(slot) {}
};

struct CPlayerBitVec {
    uint64_t m_bits = 0;
};

// Matches Source 2 IRecipientFilter vtable layout on Linux x86-64 (slots 0..5).
class IRecipientFilter {
public:
    virtual ~IRecipientFilter() = default;
    virtual NetChannelBufType_t GetNetworkBufType() const = 0;
    virtual bool IsInitMessage() const = 0;
    virtual const CPlayerBitVec& GetRecipients() const = 0;
    virtual CPlayerSlot GetPredictedPlayerSlot() const = 0;
};

class FastRecipientFilter final : public IRecipientFilter {
public:
    explicit FastRecipientFilter(uint64_t mask) noexcept {
        recipients_.m_bits = mask;
    }

    ~FastRecipientFilter() override = default;
    NetChannelBufType_t GetNetworkBufType() const override { return BUF_DEFAULT; }
    bool IsInitMessage() const override { return false; }
    const CPlayerBitVec& GetRecipients() const override { return recipients_; }
    CPlayerSlot GetPredictedPlayerSlot() const override { return CPlayerSlot(-1); }

private:
    CPlayerBitVec recipients_{};
};

// Matches Source 2 CNetMessage vtable: slot 0/1 = ~CNetMessage (D1/D0), slot 2 = AsProto().
struct CNetMessage;

struct NetMessageInfo_t {
    void* m_pBinding;
    CNetMessage* (*m_pfnAllocateMessage)();
};

using INetworkMessageInternal = NetMessageInfo_t;

inline CNetMessage* AllocateNetMessage(const INetworkMessageInternal* meta) noexcept {
    return (meta && meta->m_pfnAllocateMessage) ? meta->m_pfnAllocateMessage() : nullptr;
}

inline void* NetMessageAsProto(CNetMessage* cmsg) noexcept {
    if (!cmsg) return nullptr;
    using AsProtoFn = void* (*)(CNetMessage*);
    auto** vtable = *reinterpret_cast<void***>(cmsg);
    return reinterpret_cast<AsProtoFn>(vtable[2])(cmsg);
}

inline void DeleteNetMessage(CNetMessage* cmsg) noexcept {
    if (!cmsg) return;
    // Itanium ABI vtable[1] is the deleting destructor (D0), which invokes libengine2.so's operator delete (g_pMemAlloc).
    using DeletingDtorFn = void (*)(CNetMessage*);
    auto** vtable = *reinterpret_cast<void***>(cmsg);
    reinterpret_cast<DeletingDtorFn>(vtable[1])(cmsg);
}

// INetworkMessages::FindNetworkMessageById(int msg_id) @ vtable slot 27 (0xD8).
inline INetworkMessageInternal* FindNetworkMessageById(void* net_messages, int msg_id) noexcept {
    if (!net_messages) return nullptr;
    using FindByIdFn = INetworkMessageInternal* (*)(void*, int);
    auto** vtable = *reinterpret_cast<void***>(net_messages);
    return reinterpret_cast<FindByIdFn>(vtable[27])(net_messages, msg_id);
}

// IGameEventSystem::PostEventAbstract(CSplitScreenSlot, bool, const IRecipientFilter*, INetworkMessageInternal*, const CNetMessage*, uint64_t) @ vtable slot 16 (0x80).
inline void PostEventAbstract(
    void* game_event_system,
    CSplitScreenSlot slot,
    bool local_only,
    const IRecipientFilter* filter,
    INetworkMessageInternal* meta,
    const CNetMessage* cmsg,
    uint64_t clients) noexcept
{
    if (!game_event_system || !filter || !meta || !cmsg) return;
    using PostEventFn = void (*)(void*, CSplitScreenSlot, bool, const IRecipientFilter*, INetworkMessageInternal*, const CNetMessage*, uint64_t);
    auto** vtable = *reinterpret_cast<void***>(game_event_system);
    reinterpret_cast<PostEventFn>(vtable[16])(game_event_system, slot, local_only, filter, meta, cmsg, clients);
}

// IVEngineServer2::GetPlayerUserId(CPlayerSlot) @ vtable slot 39 (0x138).
// Returns 0xFFFF (-1 in uint16_t) when player slot is unoccupied.
inline uint16_t GetPlayerUserId(void* engine_server, int32_t slot) noexcept {
    if (!engine_server) return 0xFFFFu;
    using GetUserIdFn = uint16_t (*)(void*, CPlayerSlot);
    auto** vtable = *reinterpret_cast<void***>(engine_server);
    return reinterpret_cast<GetUserIdFn>(vtable[39])(engine_server, CPlayerSlot(slot));
}

} // namespace audio_ext::valve
