#include "audio_mixer.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif defined(__x86_64__) || defined(_M_X64)
#include <cpuid.h>
#endif

extern "C" {
void audio_mix_copy_scaled_avx512(float* dst, const float* src, size_t count, float vol) noexcept;
void audio_mix_copy_scaled_avx2(float* dst, const float* src, size_t count, float vol) noexcept;
void audio_mix_copy_scaled_sse2(float* dst, const float* src, size_t count, float vol) noexcept;
void audio_mix_two_scaled_avx512(float* dst, const float* s1, const float* s2, size_t count, float v1, float v2) noexcept;
void audio_mix_two_scaled_avx2(float* dst, const float* s1, const float* s2, size_t count, float v1, float v2) noexcept;
void audio_mix_two_scaled_sse2(float* dst, const float* s1, const float* s2, size_t count, float v1, float v2) noexcept;
void audio_mix_two_add_avx512(float* dst, const float* s1, const float* s2, size_t count) noexcept;
void audio_mix_two_add_avx2(float* dst, const float* s1, const float* s2, size_t count) noexcept;
void audio_mix_two_add_sse2(float* dst, const float* s1, const float* s2, size_t count) noexcept;
void audio_mix_add_scaled_avx512(float* dst, const float* src, size_t count, float vol) noexcept;
void audio_mix_add_scaled_avx2(float* dst, const float* src, size_t count, float vol) noexcept;
void audio_mix_add_scaled_sse2(float* dst, const float* src, size_t count, float vol) noexcept;
void audio_mix_add_inplace_avx512(float* dst, const float* src, size_t count) noexcept;
void audio_mix_add_inplace_avx2(float* dst, const float* src, size_t count) noexcept;
void audio_mix_add_inplace_sse2(float* dst, const float* src, size_t count) noexcept;
}

namespace audio_ext {

namespace {

void CopyScaledScalar(float* dst, const float* src, size_t count, float vol) noexcept {
    for (size_t i = 0; i < count; ++i) {
        dst[i] = src[i] * vol;
    }
}

void MixTwoScaledScalar(float* dst, const float* s1, const float* s2, size_t count, float v1, float v2) noexcept {
    for (size_t i = 0; i < count; ++i) {
        dst[i] = std::fmaf(s2[i], v2, s1[i] * v1);
    }
}

void MixTwoAddScalar(float* dst, const float* s1, const float* s2, size_t count) noexcept {
    for (size_t i = 0; i < count; ++i) {
        dst[i] = s1[i] + s2[i];
    }
}

void MixAddScaledScalar(float* dst, const float* src, size_t count, float vol) noexcept {
    for (size_t i = 0; i < count; ++i) {
        dst[i] = std::fmaf(src[i], vol, dst[i]);
    }
}

void MixAddInPlaceScalar(float* dst, const float* src, size_t count) noexcept {
    for (size_t i = 0; i < count; ++i) {
        dst[i] += src[i];
    }
}

#if defined(_MSC_VER) && defined(_M_X64)
// Guarded by CPUID leaf 1 ECX bit 27 (OSXSAVE) before invocation.
__declspec(noinline) uint64_t ReadXcr0Guarded() noexcept {
    return _xgetbv(0);
}
#elif defined(__x86_64__) || defined(_M_X64)
// Guarded by CPUID leaf 1 ECX bit 27 (OSXSAVE) before invocation.
__attribute__((noinline)) uint64_t ReadXcr0Guarded() noexcept {
    uint32_t eax = 0;
    uint32_t edx = 0;
    __asm__ volatile(".byte 0x0f, 0x01, 0xd0" : "=a"(eax), "=d"(edx) : "c"(0)); // xgetbv
    return (static_cast<uint64_t>(edx) << 32) | eax;
}
#endif

} // namespace

MixerIsa DetectHardwareMixerIsa() noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    int regs[4] = {0, 0, 0, 0};
    __cpuid(regs, 0);
    const unsigned int max_leaf = static_cast<unsigned int>(regs[0]);
    if (max_leaf < 7) {
        return MixerIsa::Sse2; // x86-64 architectural baseline guarantees SSE2
    }

    __cpuid(regs, 1);
    const unsigned int ecx1 = static_cast<unsigned int>(regs[2]);
    const bool has_osxsave = (ecx1 & (1u << 27)) != 0;
    const bool has_avx = (ecx1 & (1u << 28)) != 0;
    const bool has_fma = (ecx1 & (1u << 12)) != 0;
    if (!has_osxsave || !has_avx || !has_fma) {
        return MixerIsa::Sse2;
    }

    const uint64_t xcr0 = ReadXcr0Guarded();
    const bool os_ymm = (xcr0 & 0x6ull) == 0x6ull;       // XMM + YMM state enabled by OS
    const bool os_zmm = (xcr0 & 0xE6ull) == 0xE6ull;     // OPMASK + ZMM_Hi256 + Hi16_ZMM + YMM + XMM
    if (!os_ymm) {
        return MixerIsa::Sse2;
    }

    __cpuidex(regs, 7, 0);
    const unsigned int ebx7 = static_cast<unsigned int>(regs[1]);
    const bool has_avx2 = (ebx7 & (1u << 5)) != 0;
    const bool has_avx512f = (ebx7 & (1u << 16)) != 0;

    if (has_avx512f && os_zmm) {
        return MixerIsa::Avx512F;
    }
    if (has_avx2) {
        return MixerIsa::Avx2Fma;
    }
    return MixerIsa::Sse2;
#elif defined(__x86_64__) || defined(_M_X64)
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx)) {
        return MixerIsa::Sse2; // x86-64 architectural baseline guarantees SSE2
    }
    const unsigned int max_leaf = eax;
    if (max_leaf < 7) {
        return MixerIsa::Sse2;
    }

    __get_cpuid(1, &eax, &ebx, &ecx, &edx);
    const bool has_osxsave = (ecx & (1u << 27)) != 0;
    const bool has_avx = (ecx & (1u << 28)) != 0;
    const bool has_fma = (ecx & (1u << 12)) != 0;
    if (!has_osxsave || !has_avx || !has_fma) {
        return MixerIsa::Sse2;
    }

    const uint64_t xcr0 = ReadXcr0Guarded();
    const bool os_ymm = (xcr0 & 0x6ull) == 0x6ull;       // XMM + YMM state enabled by OS
    const bool os_zmm = (xcr0 & 0xE6ull) == 0xE6ull;     // OPMASK + ZMM_Hi256 + Hi16_ZMM + YMM + XMM
    if (!os_ymm) {
        return MixerIsa::Sse2;
    }

    __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx);
    const bool has_avx2 = (ebx & (1u << 5)) != 0;
    const bool has_avx512f = (ebx & (1u << 16)) != 0;

    if (has_avx512f && os_zmm) {
        return MixerIsa::Avx512F;
    }
    if (has_avx2) {
        return MixerIsa::Avx2Fma;
    }
    return MixerIsa::Sse2;
#else
    return MixerIsa::Scalar;
#endif
}

MixerIsa DetectMixerIsa() noexcept {
    const MixerIsa hw = DetectHardwareMixerIsa();
    const char* forced = std::getenv("AUDIO_FORCE_MIXER_ISA");
    if (!forced || forced[0] == '\0' || std::strcmp(forced, "auto") == 0) {
        return hw;
    }
    if (std::strcmp(forced, "scalar") == 0) {
        return MixerIsa::Scalar;
    }
    if (std::strcmp(forced, "sse2") == 0) {
        return (static_cast<int32_t>(hw) >= static_cast<int32_t>(MixerIsa::Sse2)) ? MixerIsa::Sse2 : MixerIsa::Scalar;
    }
    if (std::strcmp(forced, "avx2") == 0 || std::strcmp(forced, "avx2_fma") == 0) {
        return (static_cast<int32_t>(hw) >= static_cast<int32_t>(MixerIsa::Avx2Fma)) ? MixerIsa::Avx2Fma : hw;
    }
    if (std::strcmp(forced, "avx512") == 0 || std::strcmp(forced, "avx512f") == 0) {
        return (static_cast<int32_t>(hw) >= static_cast<int32_t>(MixerIsa::Avx512F)) ? MixerIsa::Avx512F : hw;
    }
    return hw;
}

const char* MixerIsaName(MixerIsa isa) noexcept {
    switch (isa) {
        case MixerIsa::Avx512F: return "avx512f";
        case MixerIsa::Avx2Fma: return "avx2_fma";
        case MixerIsa::Sse2: return "sse2";
        default: return "scalar";
    }
}

MixerDispatchTable GetMixerTableForIsa(MixerIsa isa) noexcept {
    switch (isa) {
        case MixerIsa::Avx512F:
            return MixerDispatchTable{
                .isa = MixerIsa::Avx512F,
                .copy_scaled = &audio_mix_copy_scaled_avx512,
                .mix_two_scaled = &audio_mix_two_scaled_avx512,
                .mix_two_add = &audio_mix_two_add_avx512,
                .mix_add_scaled = &audio_mix_add_scaled_avx512,
                .mix_add_inplace = &audio_mix_add_inplace_avx512,
            };
        case MixerIsa::Avx2Fma:
            return MixerDispatchTable{
                .isa = MixerIsa::Avx2Fma,
                .copy_scaled = &audio_mix_copy_scaled_avx2,
                .mix_two_scaled = &audio_mix_two_scaled_avx2,
                .mix_two_add = &audio_mix_two_add_avx2,
                .mix_add_scaled = &audio_mix_add_scaled_avx2,
                .mix_add_inplace = &audio_mix_add_inplace_avx2,
            };
        case MixerIsa::Sse2:
            return MixerDispatchTable{
                .isa = MixerIsa::Sse2,
                .copy_scaled = &audio_mix_copy_scaled_sse2,
                .mix_two_scaled = &audio_mix_two_scaled_sse2,
                .mix_two_add = &audio_mix_two_add_sse2,
                .mix_add_scaled = &audio_mix_add_scaled_sse2,
                .mix_add_inplace = &audio_mix_add_inplace_sse2,
            };
        default:
            return MixerDispatchTable{
                .isa = MixerIsa::Scalar,
                .copy_scaled = &CopyScaledScalar,
                .mix_two_scaled = &MixTwoScaledScalar,
                .mix_two_add = &MixTwoAddScalar,
                .mix_add_scaled = &MixAddScaledScalar,
                .mix_add_inplace = &MixAddInPlaceScalar,
            };
    }
}

const MixerDispatchTable& GetMixerDispatch() noexcept {
    static const MixerDispatchTable table = GetMixerTableForIsa(DetectMixerIsa());
    return table;
}

void CopyScaled(float* dst, size_t dst_len, const float* src, size_t src_len, float vol) noexcept {
    const size_t len = dst_len < src_len ? dst_len : src_len;
    if (vol == 0.0f) {
        if (dst_len > 0) {
            std::memset(dst, 0, dst_len * sizeof(float));
        }
        return;
    }
    if (vol == 1.0f) {
        if (len > 0 && dst != src) {
            std::memcpy(dst, src, len * sizeof(float));
        }
    } else if (len > 0) {
        GetMixerDispatch().copy_scaled(dst, src, len, vol);
    }
    if (len < dst_len) {
        std::memset(dst + len, 0, (dst_len - len) * sizeof(float));
    }
}

void MixTwoScaled(float* dst, size_t len, const float* s1, float v1, const float* s2, float v2) noexcept {
    if (len == 0) {
        return;
    }
    if (v1 == 1.0f && v2 == 1.0f) {
        GetMixerDispatch().mix_two_add(dst, s1, s2, len);
    } else {
        GetMixerDispatch().mix_two_scaled(dst, s1, s2, len, v1, v2);
    }
}

void MixAdd(float* dst, size_t dst_len, const float* src, size_t src_len, float vol) noexcept {
    if (vol == 0.0f) {
        return;
    }
    const size_t len = dst_len < src_len ? dst_len : src_len;
    if (len == 0) {
        return;
    }
    if (vol == 1.0f) {
        GetMixerDispatch().mix_add_inplace(dst, src, len);
    } else {
        GetMixerDispatch().mix_add_scaled(dst, src, len, vol);
    }
}

} // namespace audio_ext
