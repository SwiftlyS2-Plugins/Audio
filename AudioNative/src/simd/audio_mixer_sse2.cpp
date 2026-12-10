#include <cstddef>
#include <emmintrin.h>

extern "C" {

void audio_mix_copy_scaled_sse2(float* dst, const float* src, size_t count, float vol) noexcept {
    if (count == 0) return;
    const __m128 vv = _mm_set1_ps(vol);
    size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        const __m128 a0 = _mm_mul_ps(_mm_loadu_ps(src + i), vv);
        const __m128 a1 = _mm_mul_ps(_mm_loadu_ps(src + i + 4), vv);
        const __m128 a2 = _mm_mul_ps(_mm_loadu_ps(src + i + 8), vv);
        const __m128 a3 = _mm_mul_ps(_mm_loadu_ps(src + i + 12), vv);
        _mm_storeu_ps(dst + i, a0);
        _mm_storeu_ps(dst + i + 4, a1);
        _mm_storeu_ps(dst + i + 8, a2);
        _mm_storeu_ps(dst + i + 12, a3);
    }
    for (; i + 4 <= count; i += 4) {
        _mm_storeu_ps(dst + i, _mm_mul_ps(_mm_loadu_ps(src + i), vv));
    }
    for (; i < count; ++i) {
        dst[i] = src[i] * vol;
    }
}

void audio_mix_two_scaled_sse2(float* dst, const float* s1, const float* s2, size_t count, float v1, float v2) noexcept {
    if (count == 0) return;
    const __m128 vv1 = _mm_set1_ps(v1);
    const __m128 vv2 = _mm_set1_ps(v2);
    size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        const __m128 a0 = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s1 + i), vv1), _mm_mul_ps(_mm_loadu_ps(s2 + i), vv2));
        const __m128 a1 = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s1 + i + 4), vv1), _mm_mul_ps(_mm_loadu_ps(s2 + i + 4), vv2));
        const __m128 a2 = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s1 + i + 8), vv1), _mm_mul_ps(_mm_loadu_ps(s2 + i + 8), vv2));
        const __m128 a3 = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s1 + i + 12), vv1), _mm_mul_ps(_mm_loadu_ps(s2 + i + 12), vv2));
        _mm_storeu_ps(dst + i, a0);
        _mm_storeu_ps(dst + i + 4, a1);
        _mm_storeu_ps(dst + i + 8, a2);
        _mm_storeu_ps(dst + i + 12, a3);
    }
    for (; i + 4 <= count; i += 4) {
        const __m128 r = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s1 + i), vv1), _mm_mul_ps(_mm_loadu_ps(s2 + i), vv2));
        _mm_storeu_ps(dst + i, r);
    }
    for (; i < count; ++i) {
        dst[i] = s1[i] * v1 + s2[i] * v2;
    }
}

void audio_mix_two_add_sse2(float* dst, const float* s1, const float* s2, size_t count) noexcept {
    if (count == 0) return;
    size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        const __m128 a0 = _mm_add_ps(_mm_loadu_ps(s1 + i), _mm_loadu_ps(s2 + i));
        const __m128 a1 = _mm_add_ps(_mm_loadu_ps(s1 + i + 4), _mm_loadu_ps(s2 + i + 4));
        const __m128 a2 = _mm_add_ps(_mm_loadu_ps(s1 + i + 8), _mm_loadu_ps(s2 + i + 8));
        const __m128 a3 = _mm_add_ps(_mm_loadu_ps(s1 + i + 12), _mm_loadu_ps(s2 + i + 12));
        _mm_storeu_ps(dst + i, a0);
        _mm_storeu_ps(dst + i + 4, a1);
        _mm_storeu_ps(dst + i + 8, a2);
        _mm_storeu_ps(dst + i + 12, a3);
    }
    for (; i + 4 <= count; i += 4) {
        _mm_storeu_ps(dst + i, _mm_add_ps(_mm_loadu_ps(s1 + i), _mm_loadu_ps(s2 + i)));
    }
    for (; i < count; ++i) {
        dst[i] = s1[i] + s2[i];
    }
}

void audio_mix_add_scaled_sse2(float* dst, const float* src, size_t count, float vol) noexcept {
    if (count == 0) return;
    const __m128 vv = _mm_set1_ps(vol);
    size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        const __m128 a0 = _mm_add_ps(_mm_loadu_ps(dst + i), _mm_mul_ps(_mm_loadu_ps(src + i), vv));
        const __m128 a1 = _mm_add_ps(_mm_loadu_ps(dst + i + 4), _mm_mul_ps(_mm_loadu_ps(src + i + 4), vv));
        const __m128 a2 = _mm_add_ps(_mm_loadu_ps(dst + i + 8), _mm_mul_ps(_mm_loadu_ps(src + i + 8), vv));
        const __m128 a3 = _mm_add_ps(_mm_loadu_ps(dst + i + 12), _mm_mul_ps(_mm_loadu_ps(src + i + 12), vv));
        _mm_storeu_ps(dst + i, a0);
        _mm_storeu_ps(dst + i + 4, a1);
        _mm_storeu_ps(dst + i + 8, a2);
        _mm_storeu_ps(dst + i + 12, a3);
    }
    for (; i + 4 <= count; i += 4) {
        const __m128 r = _mm_add_ps(_mm_loadu_ps(dst + i), _mm_mul_ps(_mm_loadu_ps(src + i), vv));
        _mm_storeu_ps(dst + i, r);
    }
    for (; i < count; ++i) {
        dst[i] = dst[i] + src[i] * vol;
    }
}

void audio_mix_add_inplace_sse2(float* dst, const float* src, size_t count) noexcept {
    if (count == 0) return;
    size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        const __m128 a0 = _mm_add_ps(_mm_loadu_ps(dst + i), _mm_loadu_ps(src + i));
        const __m128 a1 = _mm_add_ps(_mm_loadu_ps(dst + i + 4), _mm_loadu_ps(src + i + 4));
        const __m128 a2 = _mm_add_ps(_mm_loadu_ps(dst + i + 8), _mm_loadu_ps(src + i + 8));
        const __m128 a3 = _mm_add_ps(_mm_loadu_ps(dst + i + 12), _mm_loadu_ps(src + i + 12));
        _mm_storeu_ps(dst + i, a0);
        _mm_storeu_ps(dst + i + 4, a1);
        _mm_storeu_ps(dst + i + 8, a2);
        _mm_storeu_ps(dst + i + 12, a3);
    }
    for (; i + 4 <= count; i += 4) {
        _mm_storeu_ps(dst + i, _mm_add_ps(_mm_loadu_ps(dst + i), _mm_loadu_ps(src + i)));
    }
    for (; i < count; ++i) {
        dst[i] += src[i];
    }
}

} // extern "C"
