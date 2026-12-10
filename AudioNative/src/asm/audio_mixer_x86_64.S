# Hand-tuned x86-64 SysV ABI audio mixing kernels (AVX-512F + AVX2+FMA).
# Optimized for 480-sample float32 frames (exact multiple of 16 and 8 floats)
# with full unaligned support and arbitrary-length scalar tail handling.
#
# Caller-saved registers only (rdi, rsi, rdx, rcx, rax, xmm0-xmm7/ymm0-ymm7/zmm0-zmm7).
# Zero callee-saved register clobbers. Zero stack usage.

.intel_syntax noprefix
.text

# ============================================================================
# 1. CopyScaled: dst[i] = src[i] * vol
#    rdi = float* dst, rsi = const float* src, rdx = size_t count, xmm0 = float vol
# ============================================================================
.p2align 6
.globl audio_mix_copy_scaled_avx512
.hidden audio_mix_copy_scaled_avx512
.type audio_mix_copy_scaled_avx512, @function
audio_mix_copy_scaled_avx512:
    test rdx, rdx
    jz .Lcs512_ret
    vbroadcastss zmm7, xmm0
    cmp rdx, 64
    jb .Lcs512_16_check

.p2align 4
.Lcs512_64_loop:
    vmulps zmm0, zmm7, zmmword ptr [rsi]
    vmulps zmm1, zmm7, zmmword ptr [rsi + 64]
    vmulps zmm2, zmm7, zmmword ptr [rsi + 128]
    vmulps zmm3, zmm7, zmmword ptr [rsi + 192]
    vmovups zmmword ptr [rdi], zmm0
    vmovups zmmword ptr [rdi + 64], zmm1
    vmovups zmmword ptr [rdi + 128], zmm2
    vmovups zmmword ptr [rdi + 192], zmm3
    add rsi, 256
    add rdi, 256
    sub rdx, 64
    cmp rdx, 64
    jae .Lcs512_64_loop

.Lcs512_16_check:
    cmp rdx, 16
    jb .Lcs512_tail_check

.p2align 4
.Lcs512_16_loop:
    vmulps zmm0, zmm7, zmmword ptr [rsi]
    vmovups zmmword ptr [rdi], zmm0
    add rsi, 64
    add rdi, 64
    sub rdx, 16
    cmp rdx, 16
    jae .Lcs512_16_loop

.Lcs512_tail_check:
    test rdx, rdx
    jz .Lcs512_done

.p2align 4
.Lcs512_tail_loop:
    vmulss xmm0, xmm7, dword ptr [rsi]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lcs512_tail_loop

.Lcs512_done:
    vzeroupper
.Lcs512_ret:
    ret
.size audio_mix_copy_scaled_avx512, .-audio_mix_copy_scaled_avx512

.p2align 6
.globl audio_mix_copy_scaled_avx2
.hidden audio_mix_copy_scaled_avx2
.type audio_mix_copy_scaled_avx2, @function
audio_mix_copy_scaled_avx2:
    test rdx, rdx
    jz .Lcs256_ret
    vbroadcastss ymm7, xmm0
    cmp rdx, 32
    jb .Lcs256_8_check

.p2align 4
.Lcs256_32_loop:
    vmulps ymm0, ymm7, ymmword ptr [rsi]
    vmulps ymm1, ymm7, ymmword ptr [rsi + 32]
    vmulps ymm2, ymm7, ymmword ptr [rsi + 64]
    vmulps ymm3, ymm7, ymmword ptr [rsi + 96]
    vmovups ymmword ptr [rdi], ymm0
    vmovups ymmword ptr [rdi + 32], ymm1
    vmovups ymmword ptr [rdi + 64], ymm2
    vmovups ymmword ptr [rdi + 96], ymm3
    add rsi, 128
    add rdi, 128
    sub rdx, 32
    cmp rdx, 32
    jae .Lcs256_32_loop

.Lcs256_8_check:
    cmp rdx, 8
    jb .Lcs256_tail_check

.p2align 4
.Lcs256_8_loop:
    vmulps ymm0, ymm7, ymmword ptr [rsi]
    vmovups ymmword ptr [rdi], ymm0
    add rsi, 32
    add rdi, 32
    sub rdx, 8
    cmp rdx, 8
    jae .Lcs256_8_loop

.Lcs256_tail_check:
    test rdx, rdx
    jz .Lcs256_done

.p2align 4
.Lcs256_tail_loop:
    vmulss xmm0, xmm7, dword ptr [rsi]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lcs256_tail_loop

.Lcs256_done:
    vzeroupper
.Lcs256_ret:
    ret
.size audio_mix_copy_scaled_avx2, .-audio_mix_copy_scaled_avx2

# ============================================================================
# 2. MixTwoScaled: dst[i] = fma(s2[i], v2, s1[i] * v1)
#    rdi = float* dst, rsi = const float* s1, rdx = const float* s2,
#    rcx = size_t count, xmm0 = float v1, xmm1 = float v2
# ============================================================================
.p2align 6
.globl audio_mix_two_scaled_avx512
.hidden audio_mix_two_scaled_avx512
.type audio_mix_two_scaled_avx512, @function
audio_mix_two_scaled_avx512:
    test rcx, rcx
    jz .Lm2s512_ret
    vbroadcastss zmm6, xmm0
    vbroadcastss zmm7, xmm1
    cmp rcx, 64
    jb .Lm2s512_16_check

.p2align 4
.Lm2s512_64_loop:
    vmulps zmm0, zmm6, zmmword ptr [rsi]
    vmulps zmm1, zmm6, zmmword ptr [rsi + 64]
    vmulps zmm2, zmm6, zmmword ptr [rsi + 128]
    vmulps zmm3, zmm6, zmmword ptr [rsi + 192]
    vfmadd231ps zmm0, zmm7, zmmword ptr [rdx]
    vfmadd231ps zmm1, zmm7, zmmword ptr [rdx + 64]
    vfmadd231ps zmm2, zmm7, zmmword ptr [rdx + 128]
    vfmadd231ps zmm3, zmm7, zmmword ptr [rdx + 192]
    vmovups zmmword ptr [rdi], zmm0
    vmovups zmmword ptr [rdi + 64], zmm1
    vmovups zmmword ptr [rdi + 128], zmm2
    vmovups zmmword ptr [rdi + 192], zmm3
    add rsi, 256
    add rdx, 256
    add rdi, 256
    sub rcx, 64
    cmp rcx, 64
    jae .Lm2s512_64_loop

.Lm2s512_16_check:
    cmp rcx, 16
    jb .Lm2s512_tail_check

.p2align 4
.Lm2s512_16_loop:
    vmulps zmm0, zmm6, zmmword ptr [rsi]
    vfmadd231ps zmm0, zmm7, zmmword ptr [rdx]
    vmovups zmmword ptr [rdi], zmm0
    add rsi, 64
    add rdx, 64
    add rdi, 64
    sub rcx, 16
    cmp rcx, 16
    jae .Lm2s512_16_loop

.Lm2s512_tail_check:
    test rcx, rcx
    jz .Lm2s512_done

.p2align 4
.Lm2s512_tail_loop:
    vmulss xmm0, xmm6, dword ptr [rsi]
    vfmadd231ss xmm0, xmm7, dword ptr [rdx]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdx, 4
    add rdi, 4
    dec rcx
    jnz .Lm2s512_tail_loop

.Lm2s512_done:
    vzeroupper
.Lm2s512_ret:
    ret
.size audio_mix_two_scaled_avx512, .-audio_mix_two_scaled_avx512

.p2align 6
.globl audio_mix_two_scaled_avx2
.hidden audio_mix_two_scaled_avx2
.type audio_mix_two_scaled_avx2, @function
audio_mix_two_scaled_avx2:
    test rcx, rcx
    jz .Lm2s256_ret
    vbroadcastss ymm6, xmm0
    vbroadcastss ymm7, xmm1
    cmp rcx, 32
    jb .Lm2s256_8_check

.p2align 4
.Lm2s256_32_loop:
    vmulps ymm0, ymm6, ymmword ptr [rsi]
    vmulps ymm1, ymm6, ymmword ptr [rsi + 32]
    vmulps ymm2, ymm6, ymmword ptr [rsi + 64]
    vmulps ymm3, ymm6, ymmword ptr [rsi + 96]
    vfmadd231ps ymm0, ymm7, ymmword ptr [rdx]
    vfmadd231ps ymm1, ymm7, ymmword ptr [rdx + 32]
    vfmadd231ps ymm2, ymm7, ymmword ptr [rdx + 64]
    vfmadd231ps ymm3, ymm7, ymmword ptr [rdx + 96]
    vmovups ymmword ptr [rdi], ymm0
    vmovups ymmword ptr [rdi + 32], ymm1
    vmovups ymmword ptr [rdi + 64], ymm2
    vmovups ymmword ptr [rdi + 96], ymm3
    add rsi, 128
    add rdx, 128
    add rdi, 128
    sub rcx, 32
    cmp rcx, 32
    jae .Lm2s256_32_loop

.Lm2s256_8_check:
    cmp rcx, 8
    jb .Lm2s256_tail_check

.p2align 4
.Lm2s256_8_loop:
    vmulps ymm0, ymm6, ymmword ptr [rsi]
    vfmadd231ps ymm0, ymm7, ymmword ptr [rdx]
    vmovups ymmword ptr [rdi], ymm0
    add rsi, 32
    add rdx, 32
    add rdi, 32
    sub rcx, 8
    cmp rcx, 8
    jae .Lm2s256_8_loop

.Lm2s256_tail_check:
    test rcx, rcx
    jz .Lm2s256_done

.p2align 4
.Lm2s256_tail_loop:
    vmulss xmm0, xmm6, dword ptr [rsi]
    vfmadd231ss xmm0, xmm7, dword ptr [rdx]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdx, 4
    add rdi, 4
    dec rcx
    jnz .Lm2s256_tail_loop

.Lm2s256_done:
    vzeroupper
.Lm2s256_ret:
    ret
.size audio_mix_two_scaled_avx2, .-audio_mix_two_scaled_avx2

# ============================================================================
# 3. AddTwo: dst[i] = s1[i] + s2[i]
#    rdi = float* dst, rsi = const float* s1, rdx = const float* s2, rcx = size_t count
# ============================================================================
.p2align 6
.globl audio_mix_two_add_avx512
.hidden audio_mix_two_add_avx512
.type audio_mix_two_add_avx512, @function
audio_mix_two_add_avx512:
    test rcx, rcx
    jz .La2_512_ret
    cmp rcx, 64
    jb .La2_512_16_check

.p2align 4
.La2_512_64_loop:
    vmovups zmm0, zmmword ptr [rsi]
    vmovups zmm1, zmmword ptr [rsi + 64]
    vmovups zmm2, zmmword ptr [rsi + 128]
    vmovups zmm3, zmmword ptr [rsi + 192]
    vaddps zmm0, zmm0, zmmword ptr [rdx]
    vaddps zmm1, zmm1, zmmword ptr [rdx + 64]
    vaddps zmm2, zmm2, zmmword ptr [rdx + 128]
    vaddps zmm3, zmm3, zmmword ptr [rdx + 192]
    vmovups zmmword ptr [rdi], zmm0
    vmovups zmmword ptr [rdi + 64], zmm1
    vmovups zmmword ptr [rdi + 128], zmm2
    vmovups zmmword ptr [rdi + 192], zmm3
    add rsi, 256
    add rdx, 256
    add rdi, 256
    sub rcx, 64
    cmp rcx, 64
    jae .La2_512_64_loop

.La2_512_16_check:
    cmp rcx, 16
    jb .La2_512_tail_check

.p2align 4
.La2_512_16_loop:
    vmovups zmm0, zmmword ptr [rsi]
    vaddps zmm0, zmm0, zmmword ptr [rdx]
    vmovups zmmword ptr [rdi], zmm0
    add rsi, 64
    add rdx, 64
    add rdi, 64
    sub rcx, 16
    cmp rcx, 16
    jae .La2_512_16_loop

.La2_512_tail_check:
    test rcx, rcx
    jz .La2_512_done

.p2align 4
.La2_512_tail_loop:
    vmovss xmm0, dword ptr [rsi]
    vaddss xmm0, xmm0, dword ptr [rdx]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdx, 4
    add rdi, 4
    dec rcx
    jnz .La2_512_tail_loop

.La2_512_done:
    vzeroupper
.La2_512_ret:
    ret
.size audio_mix_two_add_avx512, .-audio_mix_two_add_avx512

.p2align 6
.globl audio_mix_two_add_avx2
.hidden audio_mix_two_add_avx2
.type audio_mix_two_add_avx2, @function
audio_mix_two_add_avx2:
    test rcx, rcx
    jz .La2_256_ret
    cmp rcx, 32
    jb .La2_256_8_check

.p2align 4
.La2_256_32_loop:
    vmovups ymm0, ymmword ptr [rsi]
    vmovups ymm1, ymmword ptr [rsi + 32]
    vmovups ymm2, ymmword ptr [rsi + 64]
    vmovups ymm3, ymmword ptr [rsi + 96]
    vaddps ymm0, ymm0, ymmword ptr [rdx]
    vaddps ymm1, ymm1, ymmword ptr [rdx + 32]
    vaddps ymm2, ymm2, ymmword ptr [rdx + 64]
    vaddps ymm3, ymm3, ymmword ptr [rdx + 96]
    vmovups ymmword ptr [rdi], ymm0
    vmovups ymmword ptr [rdi + 32], ymm1
    vmovups ymmword ptr [rdi + 64], ymm2
    vmovups ymmword ptr [rdi + 96], ymm3
    add rsi, 128
    add rdx, 128
    add rdi, 128
    sub rcx, 32
    cmp rcx, 32
    jae .La2_256_32_loop

.La2_256_8_check:
    cmp rcx, 8
    jb .La2_256_tail_check

.p2align 4
.La2_256_8_loop:
    vmovups ymm0, ymmword ptr [rsi]
    vaddps ymm0, ymm0, ymmword ptr [rdx]
    vmovups ymmword ptr [rdi], ymm0
    add rsi, 32
    add rdx, 32
    add rdi, 32
    sub rcx, 8
    cmp rcx, 8
    jae .La2_256_8_loop

.La2_256_tail_check:
    test rcx, rcx
    jz .La2_256_done

.p2align 4
.La2_256_tail_loop:
    vmovss xmm0, dword ptr [rsi]
    vaddss xmm0, xmm0, dword ptr [rdx]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdx, 4
    add rdi, 4
    dec rcx
    jnz .La2_256_tail_loop

.La2_256_done:
    vzeroupper
.La2_256_ret:
    ret
.size audio_mix_two_add_avx2, .-audio_mix_two_add_avx2

# ============================================================================
# 4. MixAddScaled: dst[i] = fma(src[i], vol, dst[i])
#    rdi = float* dst, rsi = const float* src, rdx = size_t count, xmm0 = float vol
# ============================================================================
.p2align 6
.globl audio_mix_add_scaled_avx512
.hidden audio_mix_add_scaled_avx512
.type audio_mix_add_scaled_avx512, @function
audio_mix_add_scaled_avx512:
    test rdx, rdx
    jz .Lmas512_ret
    vbroadcastss zmm7, xmm0
    cmp rdx, 64
    jb .Lmas512_16_check

.p2align 4
.Lmas512_64_loop:
    vmovups zmm0, zmmword ptr [rdi]
    vmovups zmm1, zmmword ptr [rdi + 64]
    vmovups zmm2, zmmword ptr [rdi + 128]
    vmovups zmm3, zmmword ptr [rdi + 192]
    vfmadd231ps zmm0, zmm7, zmmword ptr [rsi]
    vfmadd231ps zmm1, zmm7, zmmword ptr [rsi + 64]
    vfmadd231ps zmm2, zmm7, zmmword ptr [rsi + 128]
    vfmadd231ps zmm3, zmm7, zmmword ptr [rsi + 192]
    vmovups zmmword ptr [rdi], zmm0
    vmovups zmmword ptr [rdi + 64], zmm1
    vmovups zmmword ptr [rdi + 128], zmm2
    vmovups zmmword ptr [rdi + 192], zmm3
    add rsi, 256
    add rdi, 256
    sub rdx, 64
    cmp rdx, 64
    jae .Lmas512_64_loop

.Lmas512_16_check:
    cmp rdx, 16
    jb .Lmas512_tail_check

.p2align 4
.Lmas512_16_loop:
    vmovups zmm0, zmmword ptr [rdi]
    vfmadd231ps zmm0, zmm7, zmmword ptr [rsi]
    vmovups zmmword ptr [rdi], zmm0
    add rsi, 64
    add rdi, 64
    sub rdx, 16
    cmp rdx, 16
    jae .Lmas512_16_loop

.Lmas512_tail_check:
    test rdx, rdx
    jz .Lmas512_done

.p2align 4
.Lmas512_tail_loop:
    vmovss xmm0, dword ptr [rdi]
    vfmadd231ss xmm0, xmm7, dword ptr [rsi]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lmas512_tail_loop

.Lmas512_done:
    vzeroupper
.Lmas512_ret:
    ret
.size audio_mix_add_scaled_avx512, .-audio_mix_add_scaled_avx512

.p2align 6
.globl audio_mix_add_scaled_avx2
.hidden audio_mix_add_scaled_avx2
.type audio_mix_add_scaled_avx2, @function
audio_mix_add_scaled_avx2:
    test rdx, rdx
    jz .Lmas256_ret
    vbroadcastss ymm7, xmm0
    cmp rdx, 32
    jb .Lmas256_8_check

.p2align 4
.Lmas256_32_loop:
    vmovups ymm0, ymmword ptr [rdi]
    vmovups ymm1, ymmword ptr [rdi + 32]
    vmovups ymm2, ymmword ptr [rdi + 64]
    vmovups ymm3, ymmword ptr [rdi + 96]
    vfmadd231ps ymm0, ymm7, ymmword ptr [rsi]
    vfmadd231ps ymm1, ymm7, ymmword ptr [rsi + 32]
    vfmadd231ps ymm2, ymm7, ymmword ptr [rsi + 64]
    vfmadd231ps ymm3, ymm7, ymmword ptr [rsi + 96]
    vmovups ymmword ptr [rdi], ymm0
    vmovups ymmword ptr [rdi + 32], ymm1
    vmovups ymmword ptr [rdi + 64], ymm2
    vmovups ymmword ptr [rdi + 96], ymm3
    add rsi, 128
    add rdi, 128
    sub rdx, 32
    cmp rdx, 32
    jae .Lmas256_32_loop

.Lmas256_8_check:
    cmp rdx, 8
    jb .Lmas256_tail_check

.p2align 4
.Lmas256_8_loop:
    vmovups ymm0, ymmword ptr [rdi]
    vfmadd231ps ymm0, ymm7, ymmword ptr [rsi]
    vmovups ymmword ptr [rdi], ymm0
    add rsi, 32
    add rdi, 32
    sub rdx, 8
    cmp rdx, 8
    jae .Lmas256_8_loop

.Lmas256_tail_check:
    test rdx, rdx
    jz .Lmas256_done

.p2align 4
.Lmas256_tail_loop:
    vmovss xmm0, dword ptr [rdi]
    vfmadd231ss xmm0, xmm7, dword ptr [rsi]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lmas256_tail_loop

.Lmas256_done:
    vzeroupper
.Lmas256_ret:
    ret
.size audio_mix_add_scaled_avx2, .-audio_mix_add_scaled_avx2

# ============================================================================
# 5. AddInPlace: dst[i] += src[i]
#    rdi = float* dst, rsi = const float* src, rdx = size_t count
# ============================================================================
.p2align 6
.globl audio_mix_add_inplace_avx512
.hidden audio_mix_add_inplace_avx512
.type audio_mix_add_inplace_avx512, @function
audio_mix_add_inplace_avx512:
    test rdx, rdx
    jz .Lai512_ret
    cmp rdx, 64
    jb .Lai512_16_check

.p2align 4
.Lai512_64_loop:
    vmovups zmm0, zmmword ptr [rdi]
    vmovups zmm1, zmmword ptr [rdi + 64]
    vmovups zmm2, zmmword ptr [rdi + 128]
    vmovups zmm3, zmmword ptr [rdi + 192]
    vaddps zmm0, zmm0, zmmword ptr [rsi]
    vaddps zmm1, zmm1, zmmword ptr [rsi + 64]
    vaddps zmm2, zmm2, zmmword ptr [rsi + 128]
    vaddps zmm3, zmm3, zmmword ptr [rsi + 192]
    vmovups zmmword ptr [rdi], zmm0
    vmovups zmmword ptr [rdi + 64], zmm1
    vmovups zmmword ptr [rdi + 128], zmm2
    vmovups zmmword ptr [rdi + 192], zmm3
    add rsi, 256
    add rdi, 256
    sub rdx, 64
    cmp rdx, 64
    jae .Lai512_64_loop

.Lai512_16_check:
    cmp rdx, 16
    jb .Lai512_tail_check

.p2align 4
.Lai512_16_loop:
    vmovups zmm0, zmmword ptr [rdi]
    vaddps zmm0, zmm0, zmmword ptr [rsi]
    vmovups zmmword ptr [rdi], zmm0
    add rsi, 64
    add rdi, 64
    sub rdx, 16
    cmp rdx, 16
    jae .Lai512_16_loop

.Lai512_tail_check:
    test rdx, rdx
    jz .Lai512_done

.p2align 4
.Lai512_tail_loop:
    vmovss xmm0, dword ptr [rdi]
    vaddss xmm0, xmm0, dword ptr [rsi]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lai512_tail_loop

.Lai512_done:
    vzeroupper
.Lai512_ret:
    ret
.size audio_mix_add_inplace_avx512, .-audio_mix_add_inplace_avx512

.p2align 6
.globl audio_mix_add_inplace_avx2
.hidden audio_mix_add_inplace_avx2
.type audio_mix_add_inplace_avx2, @function
audio_mix_add_inplace_avx2:
    test rdx, rdx
    jz .Lai256_ret
    cmp rdx, 32
    jb .Lai256_8_check

.p2align 4
.Lai256_32_loop:
    vmovups ymm0, ymmword ptr [rdi]
    vmovups ymm1, ymmword ptr [rdi + 32]
    vmovups ymm2, ymmword ptr [rdi + 64]
    vmovups ymm3, ymmword ptr [rdi + 96]
    vaddps ymm0, ymm0, ymmword ptr [rsi]
    vaddps ymm1, ymm1, ymmword ptr [rsi + 32]
    vaddps ymm2, ymm2, ymmword ptr [rsi + 64]
    vaddps ymm3, ymm3, ymmword ptr [rsi + 96]
    vmovups ymmword ptr [rdi], ymm0
    vmovups ymmword ptr [rdi + 32], ymm1
    vmovups ymmword ptr [rdi + 64], ymm2
    vmovups ymmword ptr [rdi + 96], ymm3
    add rsi, 128
    add rdi, 128
    sub rdx, 32
    cmp rdx, 32
    jae .Lai256_32_loop

.Lai256_8_check:
    cmp rdx, 8
    jb .Lai256_tail_check

.p2align 4
.Lai256_8_loop:
    vmovups ymm0, ymmword ptr [rdi]
    vaddps ymm0, ymm0, ymmword ptr [rsi]
    vmovups ymmword ptr [rdi], ymm0
    add rsi, 32
    add rdi, 32
    sub rdx, 8
    cmp rdx, 8
    jae .Lai256_8_loop

.Lai256_tail_check:
    test rdx, rdx
    jz .Lai256_done

.p2align 4
.Lai256_tail_loop:
    vmovss xmm0, dword ptr [rdi]
    vaddss xmm0, xmm0, dword ptr [rsi]
    vmovss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lai256_tail_loop

.Lai256_done:
    vzeroupper
.Lai256_ret:
    ret
.size audio_mix_add_inplace_avx2, .-audio_mix_add_inplace_avx2

# ============================================================================
# 6. Pure SSE2 x86-64-v1 Baseline Kernels (ZERO SSE3/SSE4.1/AVX/FMA/VEX!)
#    Guaranteed safe on every x86-64 CPU ever shipped.
# ============================================================================

# CopyScaled SSE2: rdi=dst, rsi=src, rdx=count, xmm0=vol
.p2align 6
.globl audio_mix_copy_scaled_sse2
.hidden audio_mix_copy_scaled_sse2
.type audio_mix_copy_scaled_sse2, @function
audio_mix_copy_scaled_sse2:
    test rdx, rdx
    jz .Lcs128_ret
    movaps xmm7, xmm0
    shufps xmm7, xmm7, 0x00
    cmp rdx, 16
    jb .Lcs128_4_check

.p2align 4
.Lcs128_16_loop:
    movups xmm0, xmmword ptr [rsi]
    movups xmm1, xmmword ptr [rsi + 16]
    movups xmm2, xmmword ptr [rsi + 32]
    movups xmm3, xmmword ptr [rsi + 48]
    mulps xmm0, xmm7
    mulps xmm1, xmm7
    mulps xmm2, xmm7
    mulps xmm3, xmm7
    movups xmmword ptr [rdi], xmm0
    movups xmmword ptr [rdi + 16], xmm1
    movups xmmword ptr [rdi + 32], xmm2
    movups xmmword ptr [rdi + 48], xmm3
    add rsi, 64
    add rdi, 64
    sub rdx, 16
    cmp rdx, 16
    jae .Lcs128_16_loop

.Lcs128_4_check:
    cmp rdx, 4
    jb .Lcs128_tail_check

.p2align 4
.Lcs128_4_loop:
    movups xmm0, xmmword ptr [rsi]
    mulps xmm0, xmm7
    movups xmmword ptr [rdi], xmm0
    add rsi, 16
    add rdi, 16
    sub rdx, 4
    cmp rdx, 4
    jae .Lcs128_4_loop

.Lcs128_tail_check:
    test rdx, rdx
    jz .Lcs128_ret

.p2align 4
.Lcs128_tail_loop:
    movss xmm0, dword ptr [rsi]
    mulss xmm0, xmm7
    movss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lcs128_tail_loop

.Lcs128_ret:
    ret
.size audio_mix_copy_scaled_sse2, .-audio_mix_copy_scaled_sse2

# MixTwoScaled SSE2: rdi=dst, rsi=s1, rdx=s2, rcx=count, xmm0=v1, xmm1=v2
.p2align 6
.globl audio_mix_two_scaled_sse2
.hidden audio_mix_two_scaled_sse2
.type audio_mix_two_scaled_sse2, @function
audio_mix_two_scaled_sse2:
    test rcx, rcx
    jz .Lm2s128_ret
    movaps xmm6, xmm0
    shufps xmm6, xmm6, 0x00
    movaps xmm7, xmm1
    shufps xmm7, xmm7, 0x00
    cmp rcx, 16
    jb .Lm2s128_4_check

.p2align 4
.Lm2s128_16_loop:
    movups xmm0, xmmword ptr [rsi]
    movups xmm1, xmmword ptr [rsi + 16]
    movups xmm2, xmmword ptr [rsi + 32]
    movups xmm3, xmmword ptr [rsi + 48]
    mulps xmm0, xmm6
    mulps xmm1, xmm6
    mulps xmm2, xmm6
    mulps xmm3, xmm6
    movups xmm4, xmmword ptr [rdx]
    movups xmm5, xmmword ptr [rdx + 16]
    mulps xmm4, xmm7
    mulps xmm5, xmm7
    addps xmm0, xmm4
    addps xmm1, xmm5
    movups xmm4, xmmword ptr [rdx + 32]
    movups xmm5, xmmword ptr [rdx + 48]
    mulps xmm4, xmm7
    mulps xmm5, xmm7
    addps xmm2, xmm4
    addps xmm3, xmm5
    movups xmmword ptr [rdi], xmm0
    movups xmmword ptr [rdi + 16], xmm1
    movups xmmword ptr [rdi + 32], xmm2
    movups xmmword ptr [rdi + 48], xmm3
    add rsi, 64
    add rdx, 64
    add rdi, 64
    sub rcx, 16
    cmp rcx, 16
    jae .Lm2s128_16_loop

.Lm2s128_4_check:
    cmp rcx, 4
    jb .Lm2s128_tail_check

.p2align 4
.Lm2s128_4_loop:
    movups xmm0, xmmword ptr [rsi]
    movups xmm1, xmmword ptr [rdx]
    mulps xmm0, xmm6
    mulps xmm1, xmm7
    addps xmm0, xmm1
    movups xmmword ptr [rdi], xmm0
    add rsi, 16
    add rdx, 16
    add rdi, 16
    sub rcx, 4
    cmp rcx, 4
    jae .Lm2s128_4_loop

.Lm2s128_tail_check:
    test rcx, rcx
    jz .Lm2s128_ret

.p2align 4
.Lm2s128_tail_loop:
    movss xmm0, dword ptr [rsi]
    movss xmm1, dword ptr [rdx]
    mulss xmm0, xmm6
    mulss xmm1, xmm7
    addss xmm0, xmm1
    movss dword ptr [rdi], xmm0
    add rsi, 4
    add rdx, 4
    add rdi, 4
    dec rcx
    jnz .Lm2s128_tail_loop

.Lm2s128_ret:
    ret
.size audio_mix_two_scaled_sse2, .-audio_mix_two_scaled_sse2

# AddTwo SSE2: rdi=dst, rsi=s1, rdx=s2, rcx=count
.p2align 6
.globl audio_mix_two_add_sse2
.hidden audio_mix_two_add_sse2
.type audio_mix_two_add_sse2, @function
audio_mix_two_add_sse2:
    test rcx, rcx
    jz .La2_128_ret
    cmp rcx, 16
    jb .La2_128_4_check

.p2align 4
.La2_128_16_loop:
    movups xmm0, xmmword ptr [rsi]
    movups xmm1, xmmword ptr [rsi + 16]
    movups xmm2, xmmword ptr [rsi + 32]
    movups xmm3, xmmword ptr [rsi + 48]
    movups xmm4, xmmword ptr [rdx]
    movups xmm5, xmmword ptr [rdx + 16]
    addps xmm0, xmm4
    addps xmm1, xmm5
    movups xmm4, xmmword ptr [rdx + 32]
    movups xmm5, xmmword ptr [rdx + 48]
    addps xmm2, xmm4
    addps xmm3, xmm5
    movups xmmword ptr [rdi], xmm0
    movups xmmword ptr [rdi + 16], xmm1
    movups xmmword ptr [rdi + 32], xmm2
    movups xmmword ptr [rdi + 48], xmm3
    add rsi, 64
    add rdx, 64
    add rdi, 64
    sub rcx, 16
    cmp rcx, 16
    jae .La2_128_16_loop

.La2_128_4_check:
    cmp rcx, 4
    jb .La2_128_tail_check

.p2align 4
.La2_128_4_loop:
    movups xmm0, xmmword ptr [rsi]
    movups xmm1, xmmword ptr [rdx]
    addps xmm0, xmm1
    movups xmmword ptr [rdi], xmm0
    add rsi, 16
    add rdx, 16
    add rdi, 16
    sub rcx, 4
    cmp rcx, 4
    jae .La2_128_4_loop

.La2_128_tail_check:
    test rcx, rcx
    jz .La2_128_ret

.p2align 4
.La2_128_tail_loop:
    movss xmm0, dword ptr [rsi]
    addss xmm0, dword ptr [rdx]
    movss dword ptr [rdi], xmm0
    add rsi, 4
    add rdx, 4
    add rdi, 4
    dec rcx
    jnz .La2_128_tail_loop

.La2_128_ret:
    ret
.size audio_mix_two_add_sse2, .-audio_mix_two_add_sse2

# MixAddScaled SSE2: rdi=dst, rsi=src, rdx=count, xmm0=vol
.p2align 6
.globl audio_mix_add_scaled_sse2
.hidden audio_mix_add_scaled_sse2
.type audio_mix_add_scaled_sse2, @function
audio_mix_add_scaled_sse2:
    test rdx, rdx
    jz .Lmas128_ret
    movaps xmm7, xmm0
    shufps xmm7, xmm7, 0x00
    cmp rdx, 16
    jb .Lmas128_4_check

.p2align 4
.Lmas128_16_loop:
    movups xmm0, xmmword ptr [rsi]
    movups xmm1, xmmword ptr [rsi + 16]
    movups xmm2, xmmword ptr [rsi + 32]
    movups xmm3, xmmword ptr [rsi + 48]
    mulps xmm0, xmm7
    mulps xmm1, xmm7
    mulps xmm2, xmm7
    mulps xmm3, xmm7
    movups xmm4, xmmword ptr [rdi]
    movups xmm5, xmmword ptr [rdi + 16]
    addps xmm0, xmm4
    addps xmm1, xmm5
    movups xmm4, xmmword ptr [rdi + 32]
    movups xmm5, xmmword ptr [rdi + 48]
    addps xmm2, xmm4
    addps xmm3, xmm5
    movups xmmword ptr [rdi], xmm0
    movups xmmword ptr [rdi + 16], xmm1
    movups xmmword ptr [rdi + 32], xmm2
    movups xmmword ptr [rdi + 48], xmm3
    add rsi, 64
    add rdi, 64
    sub rdx, 16
    cmp rdx, 16
    jae .Lmas128_16_loop

.Lmas128_4_check:
    cmp rdx, 4
    jb .Lmas128_tail_check

.p2align 4
.Lmas128_4_loop:
    movups xmm0, xmmword ptr [rsi]
    movups xmm1, xmmword ptr [rdi]
    mulps xmm0, xmm7
    addps xmm0, xmm1
    movups xmmword ptr [rdi], xmm0
    add rsi, 16
    add rdi, 16
    sub rdx, 4
    cmp rdx, 4
    jae .Lmas128_4_loop

.Lmas128_tail_check:
    test rdx, rdx
    jz .Lmas128_ret

.p2align 4
.Lmas128_tail_loop:
    movss xmm0, dword ptr [rsi]
    mulss xmm0, xmm7
    addss xmm0, dword ptr [rdi]
    movss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lmas128_tail_loop

.Lmas128_ret:
    ret
.size audio_mix_add_scaled_sse2, .-audio_mix_add_scaled_sse2

# AddInPlace SSE2: rdi=dst, rsi=src, rdx=count
.p2align 6
.globl audio_mix_add_inplace_sse2
.hidden audio_mix_add_inplace_sse2
.type audio_mix_add_inplace_sse2, @function
audio_mix_add_inplace_sse2:
    test rdx, rdx
    jz .Lai128_ret
    cmp rdx, 16
    jb .Lai128_4_check

.p2align 4
.Lai128_16_loop:
    movups xmm0, xmmword ptr [rdi]
    movups xmm1, xmmword ptr [rdi + 16]
    movups xmm2, xmmword ptr [rdi + 32]
    movups xmm3, xmmword ptr [rdi + 48]
    movups xmm4, xmmword ptr [rsi]
    movups xmm5, xmmword ptr [rsi + 16]
    addps xmm0, xmm4
    addps xmm1, xmm5
    movups xmm4, xmmword ptr [rsi + 32]
    movups xmm5, xmmword ptr [rsi + 48]
    addps xmm2, xmm4
    addps xmm3, xmm5
    movups xmmword ptr [rdi], xmm0
    movups xmmword ptr [rdi + 16], xmm1
    movups xmmword ptr [rdi + 32], xmm2
    movups xmmword ptr [rdi + 48], xmm3
    add rsi, 64
    add rdi, 64
    sub rdx, 16
    cmp rdx, 16
    jae .Lai128_16_loop

.Lai128_4_check:
    cmp rdx, 4
    jb .Lai128_tail_check

.p2align 4
.Lai128_4_loop:
    movups xmm0, xmmword ptr [rdi]
    movups xmm1, xmmword ptr [rsi]
    addps xmm0, xmm1
    movups xmmword ptr [rdi], xmm0
    add rsi, 16
    add rdi, 16
    sub rdx, 4
    cmp rdx, 4
    jae .Lai128_4_loop

.Lai128_tail_check:
    test rdx, rdx
    jz .Lai128_ret

.p2align 4
.Lai128_tail_loop:
    movss xmm0, dword ptr [rdi]
    addss xmm0, dword ptr [rsi]
    movss dword ptr [rdi], xmm0
    add rsi, 4
    add rdi, 4
    dec rdx
    jnz .Lai128_tail_loop

.Lai128_ret:
    ret
.size audio_mix_add_inplace_sse2, .-audio_mix_add_inplace_sse2

.section .note.GNU-stack,"",@progbits
