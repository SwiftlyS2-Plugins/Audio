#include "cs2_bridge.h"

#include <swiftlys2/sw_extension.h>

#include <cstdio>
#include <memory>

namespace {

std::unique_ptr<audio_ext::Cs2Bridge> g_bridge;

void OnExtensionUnload(void* /*user_data*/) {
    if (g_bridge) {
        g_bridge->Shutdown();
        g_bridge.reset();
    }
    std::printf("[audio_native] Unloaded cleanly.\n");
    std::fflush(stdout);
}

} // namespace

SW_API int32_t sw_extension_init(const sw_init_context* ctx) {
    if (!ctx || !ctx->core) {
        return SW_E_INVALID_ARG;
    }

    const sw_init_00001* init_iface = nullptr;
    const sw_memory_00001* memory_iface = nullptr;
    const sw_shared_00001* shared_iface = nullptr;

    // Try SwCore00002 first (newer SwiftlyS2), then gracefully fall back to SwCore00001 (e.g. v1.5.4-beta.5).
    const sw_core_00002* core2 = nullptr;
    if (ctx->core(ctx, SW_IFACE_CORE_00002, &core2) == SW_OK && core2 && core2->init && core2->query_interface) {
        init_iface = core2->init;
        (void)core2->query_interface(core2, SW_IFACE_MEMORY, &memory_iface);
        (void)core2->query_interface(core2, SW_IFACE_SHARED, &shared_iface);
    } else {
        const sw_core_00001* core1 = nullptr;
        if (ctx->core(ctx, SW_IFACE_CORE_00001, &core1) != SW_OK || !core1 || !core1->init) {
            std::fprintf(stderr, "[audio_native] Neither SwCore00002 nor SwCore00001 is available\n");
            return SW_E_FAILED;
        }
        init_iface = core1->init;
        memory_iface = core1->memory;
        shared_iface = core1->shared;
    }

    if (!memory_iface) {
        std::fprintf(stderr, "[audio_native] SwMemory00001 interface unavailable\n");
        return SW_E_FAILED;
    }

    if (init_iface->set_info(
            init_iface,
            "AudioNative",
            "2.0.0",
            "samyyc",
            "Native C++/x86-64 ASM VoIP audio engine (static hidden libopus 1.5.2 / engine2 Opus)") != SW_OK)
    {
        return SW_E_FAILED;
    }

    (void)init_iface->set_unload_callback(init_iface, &OnExtensionUnload, nullptr);

    g_bridge = std::make_unique<audio_ext::Cs2Bridge>();
    if (!g_bridge->Initialize(memory_iface, shared_iface)) {
        g_bridge.reset();
        return SW_E_FAILED;
    }

    return SW_OK;
}
