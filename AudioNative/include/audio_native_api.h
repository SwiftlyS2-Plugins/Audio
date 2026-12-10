#ifndef AUDIO_NATIVE_API_H
#define AUDIO_NATIVE_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_NATIVE_SHARED_KEY "audio.native.v1"
#define AUDIO_NATIVE_ABI_VERSION 2

#define AUDIO_NATIVE_SAMPLE_RATE 48000
#define AUDIO_NATIVE_CHANNELS 1
#define AUDIO_NATIVE_FRAME_SIZE 480
#define AUDIO_NATIVE_FRAME_BYTES (AUDIO_NATIVE_FRAME_SIZE * 4)
#define AUDIO_NATIVE_MAX_PACKETS 3
#define AUDIO_NATIVE_TICK_MS 30
#define AUDIO_NATIVE_OPUS_MAX_BYTES 1275
#define AUDIO_NATIVE_MAX_PLAYERS 64

typedef uint32_t audio_source_handle;
typedef uint32_t audio_channel_handle;

#define AUDIO_INVALID_HANDLE ((uint32_t)0)

typedef enum audio_perf_mode {
    AUDIO_MODE_QUALITY = 0,     /* AUDIO, C=10, pred=0, signal=MUSIC (or AUTO override) */
    AUDIO_MODE_BALANCED = 1,    /* RESTRICTED_LOWDELAY, C=5, pred=0 (default) */
    AUDIO_MODE_PERFORMANCE = 2, /* RESTRICTED_LOWDELAY, C=2, pred=0 */
    AUDIO_MODE_EXTREME = 3      /* RESTRICTED_LOWDELAY, C=0, pred=1 */
} audio_perf_mode;

typedef enum audio_opus_backend {
    AUDIO_OPUS_STATIC = 0,      /* Hidden static libopus 1.5.2 (default) */
    AUDIO_OPUS_ENGINE2 = 1      /* Runtime dlsym from CS2 libengine2.so */
} audio_opus_backend;

typedef struct audio_native_stats {
    uint64_t audio_ticks;
    uint64_t main_ticks;
    uint64_t voice_msgs_built;
    uint64_t voice_msgs_sent;
    uint64_t opus_frames_encoded;
    uint64_t total_opus_bytes;
    uint64_t silk_hybrid_frames;
    uint64_t celt_frames;
    uint64_t online_mask;
    int32_t opus_complexity;
    int32_t mixer_isa; /* 0=scalar, 1=sse2, 2=avx2_fma, 3=avx512f */
    int32_t mode;
    int32_t opus_backend;
    int32_t opus_application;
    int32_t opus_signal;
    int32_t opus_prediction_disabled;
    int32_t opus_bitrate;
} audio_native_stats;

typedef struct audio_native_api_v1 {
    uint32_t abi_version;
    uint32_t struct_size;

    /* Engine control */
    int32_t (*set_running)(int32_t running);
    int32_t (*set_opus_complexity)(int32_t complexity);
    int32_t (*get_opus_complexity)(void);
    void (*opus_reset)(int32_t slot); /* -1 for all */

    /* Audio sources (48kHz mono F32LE PCM) */
    audio_source_handle (*create_source_f32)(const float* samples, uint32_t sample_count);
    audio_source_handle (*create_source_pcm_bytes)(const uint8_t* pcm_bytes, uint32_t byte_count);
    audio_source_handle (*create_source_from_file)(const char* path);
    void (*destroy_source)(audio_source_handle source);
    int32_t (*get_source_frame_count)(audio_source_handle source);

    /* Channels */
    audio_channel_handle (*use_channel)(const char* id);
    int32_t (*channel_set_source)(audio_channel_handle ch, audio_source_handle source);
    int32_t (*channel_play)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_play_all)(audio_channel_handle ch);
    int32_t (*channel_stop)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_stop_all)(audio_channel_handle ch);
    int32_t (*channel_pause)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_pause_all)(audio_channel_handle ch);
    int32_t (*channel_resume)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_resume_all)(audio_channel_handle ch);
    int32_t (*channel_reset)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_reset_all)(audio_channel_handle ch);
    int32_t (*channel_set_volume)(audio_channel_handle ch, int32_t slot, float volume);
    int32_t (*channel_set_volume_all)(audio_channel_handle ch, float volume);
    float (*channel_get_volume)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_mute)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_unmute)(audio_channel_handle ch, int32_t slot);
    int32_t (*channel_mute_all)(audio_channel_handle ch);
    int32_t (*channel_unmute_all)(audio_channel_handle ch);

    /* Online mask & telemetry */
    uint64_t (*get_online_mask)(void);
    void (*set_online_mask_override)(int32_t enabled, uint64_t mask);
    void (*get_stats)(audio_native_stats* out_stats);
    void (*reset_stats)(void);
    int32_t (*dump_stats_json)(const char* json_path);

    /* Benchmark harness controls (mirroring console commands) */
    int32_t (*bench_load)(const char* ch1_path, const char* ch2_path);
    int32_t (*bench_start)(const char* workload);
    int32_t (*bench_stop)(void);

    /* Phase 2: performance modes, backend selection, and individual Opus overrides */
    int32_t (*set_mode)(int32_t mode);
    int32_t (*set_opus_backend)(int32_t backend);
    int32_t (*set_opus_application)(int32_t application);
    int32_t (*set_opus_signal)(int32_t signal);
    int32_t (*set_opus_prediction_disabled)(int32_t disabled);
    int32_t (*set_opus_bitrate)(int32_t bitrate_bps); /* 0 or -1000 = Opus AUTO */
    int32_t (*bench_mode)(const char* mode, const char* backend, int32_t bitrate_bps, const char* signal);
    const char* (*get_native_isa_name)(void);
} audio_native_api_v1;

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_NATIVE_API_H */
