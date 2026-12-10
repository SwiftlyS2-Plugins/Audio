#pragma once

#include <cstddef>
#include <cstdint>

namespace audio_ext {

enum class MixerIsa : int32_t {
    Scalar = 0,
    Sse2 = 1,
    Avx2Fma = 2,
    Avx512F = 3,
};

struct MixerDispatchTable {
    MixerIsa isa;
    void (*copy_scaled)(float* dst, const float* src, size_t count, float vol) noexcept;
    void (*mix_two_scaled)(float* dst, const float* s1, const float* s2, size_t count, float v1, float v2) noexcept;
    void (*mix_two_add)(float* dst, const float* s1, const float* s2, size_t count) noexcept;
    void (*mix_add_scaled)(float* dst, const float* src, size_t count, float vol) noexcept;
    void (*mix_add_inplace)(float* dst, const float* src, size_t count) noexcept;
};

// Returns active dispatch table (respecting AUDIO_FORCE_MIXER_ISA env override safely).
const MixerDispatchTable& GetMixerDispatch() noexcept;
// Hardware CPUID + OS XCR0 detection (ignores env override).
MixerIsa DetectHardwareMixerIsa() noexcept;
// Effective ISA after applying AUDIO_FORCE_MIXER_ISA=auto|scalar|sse2|avx2|avx512 (clamped to HW support).
MixerIsa DetectMixerIsa() noexcept;
const char* MixerIsaName(MixerIsa isa) noexcept;

// High-level fast paths matching AudioMixer.cs semantics.
void CopyScaled(float* dst, size_t dst_len, const float* src, size_t src_len, float vol) noexcept;
void MixTwoScaled(float* dst, size_t len, const float* s1, float v1, const float* s2, float v2) noexcept;
void MixAdd(float* dst, size_t dst_len, const float* src, size_t src_len, float vol) noexcept;

// Explicit ISA tables for unit-test parity verification (only invoke ISA supported by CPU).
MixerDispatchTable GetMixerTableForIsa(MixerIsa isa) noexcept;

} // namespace audio_ext
