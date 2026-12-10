#pragma once

#include <cstdint>
#include <string>

namespace audio_ext {

struct NativeAudioConfig {
    int32_t opus_complexity = 10;           // 0..10
    bool opus_low_delay = true;             // true = RESTRICTED_LOWDELAY (pure CELT), false = AUDIO
    std::string opus_backend = "static";    // static | engine2
    std::string native_isa = "auto";        // auto | compat | avx2 | avx512
};

// Lightweight zero-dependency JSON parser for audio_native.json.
// Returns true if file existed and was read. Missing file leaves defaults intact and returns false.
bool LoadNativeAudioConfig(const char* path, NativeAudioConfig& out);

} // namespace audio_ext
