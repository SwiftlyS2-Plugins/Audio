#ifndef AUDIO_NATIVE_API_H
#define AUDIO_NATIVE_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_NATIVE_SHARED_KEY "audio.native.v1"
#define AUDIO_NATIVE_ABI_VERSION 3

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

typedef struct audio_native_stats {
    uint64_t audio_ticks;
    uint64_t main_ticks;
    uint64_t voice_msgs_built;
    uint64_t voice_msgs_sent;
    uint64_t opus_frames_encoded;
    uint64_t total_opus_bytes;
    uint64_t online_mask;
    int32_t opus_complexity;
    int32_t opus_application;
    int32_t mixer_isa; /* 0=scalar, 1=sse2, 2=avx2_fma, 3=avx512f */
} audio_native_stats;

typedef struct audio_native_api_v1 {
    uint32_t abi_version;
    uint32_t struct_size;

    /* Engine & Opus control (static hidden libopus 1.5.2) */
    int32_t (*set_running)(int32_t running);
    int32_t (*set_opus_complexity)(int32_t complexity);
    int32_t (*get_opus_complexity)(void);
    int32_t (*set_opus_application)(int32_t application);
    void (*opus_reset)(int32_t slot); /* -1 for all */

    /* Audio sources (48kHz mono F32LE PCM) */
    audio_source_handle (*create_source_f32)(const float* samples, uint32_t sample_count);
    audio_source_handle (*create_source_pcm_bytes)(const uint8_t* pcm_bytes, uint32_t byte_count);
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

    /* Inspection */
    uint64_t (*get_online_mask)(void);
    void (*get_stats)(audio_native_stats* out_stats);
    const char* (*get_native_isa_name)(void);
} audio_native_api_v1;

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_NATIVE_API_H */
