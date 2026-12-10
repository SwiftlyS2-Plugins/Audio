#include "engine2_opus.h"

#include <cstring>
#include <dlfcn.h>
#include <link.h>

#ifdef AUDIO_HAVE_STATIC_OPUS
#define OPUS_EXPORT __attribute__((visibility("hidden")))
#include <opus.h>
#endif

namespace audio_ext {

namespace {

struct PhdrSearchCtx {
    std::string found_path;
};

int FindEngine2PhdrCallback(struct dl_phdr_info* info, size_t /*size*/, void* data) {
    if (!info || !info->dlpi_name || info->dlpi_name[0] == '\0') {
        return 0;
    }
    const char* name = info->dlpi_name;
    const size_t len = std::strlen(name);
    static constexpr const char kSuffix[] = "libengine2.so";
    static constexpr size_t kSuffixLen = sizeof(kSuffix) - 1;
    if (len >= kSuffixLen && std::strcmp(name + len - kSuffixLen, kSuffix) == 0) {
        if (len == kSuffixLen || name[len - kSuffixLen - 1] == '/') {
            auto* ctx = static_cast<PhdrSearchCtx*>(data);
            ctx->found_path = name;
            return 1;
        }
    }
    return 0;
}

template <typename Fn>
bool ResolveSym(void* handle, const char* name, Fn& out) noexcept {
    out = reinterpret_cast<Fn>(dlsym(handle, name));
    return out != nullptr;
}

std::string PathForSymbol(const void* sym) {
    Dl_info dli{};
    if (sym && dladdr(sym, &dli) != 0 && dli.dli_fname) {
        return std::string(dli.dli_fname);
    }
    return {};
}

} // namespace

const char* OpusBackendName(OpusBackendKind kind) noexcept {
    return kind == OpusBackendKind::Engine2 ? "engine2" : "static";
}

bool LoadStaticOpus(Engine2OpusApi& api, std::string* err_out) {
    (void)err_out;
    UnloadEngine2Opus(api);
#ifdef AUDIO_HAVE_STATIC_OPUS
    api.encoder_create = reinterpret_cast<Engine2OpusApi::CreateFn>(&::opus_encoder_create);
    api.encode_float = reinterpret_cast<Engine2OpusApi::EncodeFloatFn>(&::opus_encode_float);
    api.encoder_ctl = reinterpret_cast<Engine2OpusApi::EncoderCtlFn>(&::opus_encoder_ctl);
    api.encoder_destroy = reinterpret_cast<Engine2OpusApi::DestroyFn>(&::opus_encoder_destroy);
    api.decoder_create = reinterpret_cast<Engine2OpusApi::DecCreateFn>(&::opus_decoder_create);
    api.decode_float = reinterpret_cast<Engine2OpusApi::DecFloatFn>(&::opus_decode_float);
    api.decoder_destroy = reinterpret_cast<Engine2OpusApi::DecDestroyFn>(&::opus_decoder_destroy);
    api.get_version_string = &::opus_get_version_string;
    api.strerror_fn = &::opus_strerror;
    api.dl_handle = nullptr;
    api.owns_handle = false;
    api.kind = OpusBackendKind::Static;
    api.resolved_path = "static:libopus-1.5.2";
    const char* ver = api.get_version_string ? api.get_version_string() : "libopus 1.5.2";
    api.version_string = ver ? ver : "libopus 1.5.2";
    return true;
#else
    if (err_out) {
        *err_out = "Static libopus was not compiled into this binary";
    }
    return false;
#endif
}

bool LoadEngine2Opus(Engine2OpusApi& api, const char* explicit_engine2_path, std::string* err_out) {
    UnloadEngine2Opus(api);

    void* handle = nullptr;
    bool owns = false;

    if (explicit_engine2_path && explicit_engine2_path[0] != '\0') {
        handle = dlopen(explicit_engine2_path, RTLD_LAZY | RTLD_LOCAL);
        if (!handle) {
            if (err_out) {
                const char* e = dlerror();
                *err_out = std::string("dlopen(") + explicit_engine2_path + ") failed: " + (e ? e : "unknown");
            }
            return false;
        }
        owns = true;
    } else {
        // 1. Fast path: libengine2.so already loaded in the CS2 process.
        handle = dlopen("libengine2.so", RTLD_NOLOAD | RTLD_LAZY);

        // 2. Full path lookup via dl_iterate_phdr in case soname is qualified.
        if (!handle) {
            PhdrSearchCtx ctx;
            dl_iterate_phdr(&FindEngine2PhdrCallback, &ctx);
            if (!ctx.found_path.empty()) {
                handle = dlopen(ctx.found_path.c_str(), RTLD_NOLOAD | RTLD_LAZY);
            }
        }

        // 3. Fallback to RTLD_DEFAULT (verified below to not be system libopus.so).
        if (!handle) {
            handle = RTLD_DEFAULT;
        }
    }

    const bool ok =
        ResolveSym(handle, "opus_encoder_create", api.encoder_create) &&
        ResolveSym(handle, "opus_encode_float", api.encode_float) &&
        ResolveSym(handle, "opus_encoder_ctl", api.encoder_ctl) &&
        ResolveSym(handle, "opus_encoder_destroy", api.encoder_destroy);

    if (!ok) {
        if (err_out) {
            *err_out = "Failed to resolve required Opus encoder symbols from libengine2.so";
        }
        if (owns && handle && handle != RTLD_DEFAULT) {
            dlclose(handle);
        }
        api = Engine2OpusApi{};
        return false;
    }

    ResolveSym(handle, "opus_decoder_create", api.decoder_create);
    ResolveSym(handle, "opus_decode_float", api.decode_float);
    ResolveSym(handle, "opus_decoder_destroy", api.decoder_destroy);
    ResolveSym(handle, "opus_get_version_string", api.get_version_string);
    ResolveSym(handle, "opus_strerror", api.strerror_fn);

    api.dl_handle = (handle == RTLD_DEFAULT) ? nullptr : handle;
    api.owns_handle = owns;
    api.kind = OpusBackendKind::Engine2;
    api.resolved_path = PathForSymbol(reinterpret_cast<const void*>(api.encode_float));
    if (api.resolved_path.empty() && explicit_engine2_path) {
        api.resolved_path = explicit_engine2_path;
    }

    // Safety check: refuse to accidentally bind external system libopus.so!
    if (api.resolved_path.find("libopus") != std::string::npos) {
        if (err_out) {
            *err_out = "Refusing external libopus binding: resolved to " + api.resolved_path;
        }
        UnloadEngine2Opus(api);
        return false;
    }

    const char* ver = api.get_version_string ? api.get_version_string() : "libengine2 opus";
    api.version_string = (ver && ver[0] != '\0') ? std::string(ver) : std::string("libengine2 opus");
    return true;
}

void UnloadEngine2Opus(Engine2OpusApi& api) noexcept {
    if (api.owns_handle && api.dl_handle) {
        dlclose(api.dl_handle);
    }
    api = Engine2OpusApi{};
}

} // namespace audio_ext
