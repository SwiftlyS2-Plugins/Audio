#pragma once

#include <cstdint>
#include <string>

namespace audio_ext {

constexpr int kOpusOk = 0;
constexpr int kOpusAuto = -1000;
constexpr int kOpusBitrateMax = -1;

constexpr int kOpusApplicationVoip = 2048;
constexpr int kOpusApplicationAudio = 2049;
constexpr int kOpusApplicationRestrictedLowdelay = 2051;

constexpr int kOpusSignalVoice = 3001;
constexpr int kOpusSignalMusic = 3002;

constexpr int kOpusSetApplicationRequest = 4000;
constexpr int kOpusSetBitrateRequest = 4002;
constexpr int kOpusSetComplexityRequest = 4010;
constexpr int kOpusGetComplexityRequest = 4011;
constexpr int kOpusSetSignalRequest = 4024;
constexpr int kOpusResetState = 4028;
constexpr int kOpusSetPredictionDisabledRequest = 4042;

enum class OpusBackendKind : int32_t {
    Static = 0,   // Statically linked hidden libopus 1.5.2 (default)
    Engine2 = 1,  // Runtime dlsym from CS2 libengine2.so
};

struct OpusEncoderOpaque;
struct OpusDecoderOpaque;

struct Engine2OpusApi {
    using CreateFn = OpusEncoderOpaque* (*)(int32_t fs, int channels, int application, int* error);
    using EncodeFloatFn = int32_t (*)(OpusEncoderOpaque* st, const float* pcm, int frame_size, uint8_t* data, int32_t max_data_bytes);
    using EncoderCtlFn = int (*)(OpusEncoderOpaque* st, int request, ...);
    using DestroyFn = void (*)(OpusEncoderOpaque* st);

    using DecCreateFn = OpusDecoderOpaque* (*)(int32_t fs, int channels, int* error);
    using DecFloatFn = int (*)(OpusDecoderOpaque* st, const uint8_t* data, int32_t len, float* pcm, int frame_size, int decode_fec);
    using DecDestroyFn = void (*)(OpusDecoderOpaque* st);
    using VersionFn = const char* (*)(void);
    using StrErrorFn = const char* (*)(int error);

    CreateFn encoder_create = nullptr;
    EncodeFloatFn encode_float = nullptr;
    EncoderCtlFn encoder_ctl = nullptr;
    DestroyFn encoder_destroy = nullptr;

    DecCreateFn decoder_create = nullptr;
    DecFloatFn decode_float = nullptr;
    DecDestroyFn decoder_destroy = nullptr;
    VersionFn get_version_string = nullptr;
    StrErrorFn strerror_fn = nullptr;

    void* dl_handle = nullptr;
    bool owns_handle = false;
    OpusBackendKind kind = OpusBackendKind::Static;
    std::string resolved_path;
    std::string version_string;

    bool IsLoaded() const noexcept {
        return encoder_create && encode_float && encoder_ctl && encoder_destroy;
    }

    bool HasDecoder() const noexcept {
        return decoder_create && decode_float && decoder_destroy;
    }
};

// Binds directly to statically-linked hidden libopus 1.5.2 (zero dynamic linkage, zero symbol leakage).
bool LoadStaticOpus(Engine2OpusApi& api, std::string* err_out = nullptr);

// Resolves Opus symbols from an already-loaded libengine2.so (inside CS2)
// or from an explicit libengine2.so path (for standalone unit tests).
bool LoadEngine2Opus(Engine2OpusApi& api, const char* explicit_engine2_path = nullptr, std::string* err_out = nullptr);

void UnloadEngine2Opus(Engine2OpusApi& api) noexcept;

const char* OpusBackendName(OpusBackendKind kind) noexcept;

} // namespace audio_ext
