#include <cstddef>
#include <immintrin.h>

extern "C" {

void audio_mix_copy_scaled_avx2(float* dst, const float* src, size_t count, float vol) noexcept {
    if (count == 0) return;
    const __m256 vv = _mm256_set1_ps(vol);
    size_t i = 0;
    for (; i + 32 <= count; i += 32) {
        const __m256 a0 = _mm256_mul_ps(_mm256_loadu_ps(src + i), vv);
        const __m256 a1 = _mm256_mul_ps(_mm256_loadu_ps(src + i + 8), vv);
        const __m256 a2 = _mm256_mul_ps(_mm256_loadu_ps(src + i + 16), vv);
        const __m256 a3 = _mm256_mul_ps(_mm256_loadu_ps(src + i + 24), vv);
        _mm256_storeu_ps(dst + i, a0);
        _mm256_storeu_ps(dst + i + 8, a1);
        _mm256_storeu_ps(dst + i + 16, a2);
        _mm256_storeu_ps(dst + i + 24, a3);
    }
    for (; i + 8 <= count; i += 8) {
        _mm256_storeu_ps(dst + i, _mm256_mul_ps(_mm256_loadu_ps(src + i), vv));
    }
    for (; i < count; ++i) {
        dst[i] = src[i] * vol;
    }
    _mm256_zeroupper();
}

void audio_mix_two_scaled_avx2(float* dst, const float* s1, const float* s2, size_t count, float v1, float v2) noexcept {
    if (count == 0) return;
    const __m256 vv1 = _mm256_set1_ps(v1);
    const __m256 vv2 = _mm256_set1_ps(v2);
    size_t i = 0;
    for (; i + 32 <= count; i += 32) {
        const __m256 a0 = _mm256_fmadd_ps(vv2, _mm256_loadu_ps(s2 + i), _mm256_mul_ps(vv1, _mm256_loadu_ps(s1 + i)));
        const __m256 a1 = _mm256_fmadd_ps(vv2, _mm256_loadu_ps(s2 + i + 8), _mm256_mul_ps(vv1, _mm256_loadu_ps(s1 + i + 8)));
        const __m256 a2 = _mm256_fmadd_ps(vv2, _mm256_loadu_ps(s2 + i + 16), _mm256_mul_ps(vv1, _mm256_loadu_ps(s1 + i + 16)));
        const __m256 a3 = _mm256_fmadd_ps(vv2, _mm256_loadu_ps(s2 + i + 24), _mm256_mul_ps(vv1, _mm256_loadu_ps(s1 + i + 24)));
        _mm256_storeu_ps(dst + i, a0);
        _mm256_storeu_ps(dst + i + 8, a1);
        _mm256_storeu_ps(dst + i + 16, a2);
        _mm256_storeu_ps(dst + i + 24, a3);
    }
    for (; i + 8 <= count; i += 8) {
        const __m256 r = _mm256_fmadd_ps(vv2, _mm256_loadu_ps(s2 + i), _mm256_mul_ps(vv1, _mm256_loadu_ps(s1 + i)));
        _mm256_storeu_ps(dst + i, r);
    }
    const __m128 sv1 = _mm_set_ss(v1);
    const __m128 sv2 = _mm_set_ss(v2);
    for (; i < count; ++i) {
        const __m128 p1 = _mm_mul_ss(sv1, _mm_load_ss(s1 + i));
        const __m128 r = _mm_fmadd_ss(sv2, _mm_load_ss(s2 + i), p1);
        _mm_store_ss(dst + i, r);
    }
    _mm256_zeroupper();
}

void audio_mix_two_add_avx2(float* dst, const float* s1, const float* s2, size_t count) noexcept {
    if (count == 0) return;
    size_t i = 0;
    for (; i + 32 <= count; i += 32) {
        const __m256 a0 = _mm256_add_ps(_mm256_loadu_ps(s1 + i), _mm256_loadu_ps(s2 + i));
        const __m256 a1 = _mm256_add_ps(_mm256_loadu_ps(s1 + i + 8), _mm256_loadu_ps(s2 + i + 8));
        const __m256 a2 = _mm256_add_ps(_mm256_loadu_ps(s1 + i + 16), _mm256_loadu_ps(s2 + i + 16));
        const __m256 a3 = _mm256_add_ps(_mm256_loadu_ps(s1 + i + 24), _mm256_loadu_ps(s2 + i + 24));
        _mm256_storeu_ps(dst + i, a0);
        _mm256_storeu_ps(dst + i + 8, a1);
        _mm256_storeu_ps(dst + i + 16, a2);
        _mm256_storeu_ps(dst + i + 24, a3);
    }
    for (; i + 8 <= count; i += 8) {
        _mm256_storeu_ps(dst + i, _mm256_add_ps(_mm256_loadu_ps(s1 + i), _mm256_loadu_ps(s2 + i)));
    }
    for (; i < count; ++i) {
        dst[i] = s1[i] + s2[i];
    }
    _mm256_zeroupper();
}

void audio_mix_add_scaled_avx2(float* dst, const float* src, size_t count, float vol) noexcept {
    if (count == 0) return;
    const __m256 vv = _mm256_set1_ps(vol);
    size_t i = 0;
    for (; i + 32 <= count; i += 32) {
        const __m256 a0 = _mm256_fmadd_ps(vv, _mm256_loadu_ps(src + i), _mm256_loadu_ps(dst + i));
        const __m256 a1 = _mm256_fmadd_ps(vv, _mm256_loadu_ps(src + i + 8), _mm256_loadu_ps(dst + i + 8));
        const __m256 a2 = _mm256_fmadd_ps(vv, _mm256_loadu_ps(src + i + 16), _mm256_loadu_ps(dst + i + 16));
        const __m256 a3 = _mm256_fmadd_ps(vv, _mm256_loadu_ps(src + i + 24), _mm256_loadu_ps(dst + i + 24));
        _mm256_storeu_ps(dst + i, a0);
        _mm256_storeu_ps(dst + i + 8, a1);
        _mm256_storeu_ps(dst + i + 16, a2);
        _mm256_storeu_ps(dst + i + 24, a3);
    }
    for (; i + 8 <= count; i += 8) {
        const __m256 r = _mm256_fmadd_ps(vv, _mm256_loadu_ps(src + i), _mm256_loadu_ps(dst + i));
        _mm256_storeu_ps(dst + i, r);
    }
    const __m128 sv = _mm_set_ss(vol);
    for (; i < count; ++i) {
        const __m128 r = _mm_fmadd_ss(sv, _mm_load_ss(src + i), _mm_load_ss(dst + i));
        _mm_store_ss(dst + i, r);
    }
    _mm256_zeroupper();
}

void audio_mix_add_inplace_avx2(float* dst, const float* src, size_t count) noexcept {
    if (count == 0) return;
    size_t i = 0;
    for (; i + 32 <= count; i += 32) {
        const __m256 a0 = _mm256_add_ps(_mm256_loadu_ps(dst + i), _mm256_loadu_ps(src + i));
        const __m256 a1 = _mm256_add_ps(_mm256_loadu_ps(dst + i + 8), _mm256_loadu_ps(src + i + 8));
        const __m256 a2 = _mm256_add_ps(_mm256_loadu_ps(dst + i + 16), _mm256_loadu_ps(src + i + 16));
        const __m256 a3 = _mm256_add_ps(_mm256_loadu_ps(dst + i + 24), _mm256_loadu_ps(src + i + 24));
        _mm256_storeu_ps(dst + i, a0);
        _mm256_storeu_ps(dst + i + 8, a1);
        _mm256_storeu_ps(dst + i + 16, a2);
        _mm256_storeu_ps(dst + i + 24, a3);
    }
    for (; i + 8 <= count; i += 8) {
        _mm256_storeu_ps(dst + i, _mm256_add_ps(_mm256_loadu_ps(dst + i), _mm256_loadu_ps(src + i)));
    }
    for (; i < count; ++i) {
        dst[i] += src[i];
    }
    _mm256_zeroupper();
}

} // extern "C"
