#define _GNU_SOURCE
#include <swiftlys2/sw_extension.h>

#include <cpuid.h>
#include <ctype.h>
#include <dlfcn.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Universal x86-64-v1 (SSE2-only) SwiftlyS2 extension loader for audio_native.
 * Compiled strictly with -march=x86-64 -mno-sse3 ... -mno-avx512f so it can NEVER
 * execute a post-SSE2 instruction on low-end CPUs.
 *
 * Inspects CPUID + OS XCR0 (xgetbv(0)) and dlopens the optimal sibling backend:
 *   backends/audio_native_avx2.so   (x86-64-v3: AVX2+FMA+BMI2; includes runtime AVX-512F ASM mixer)
 *   backends/audio_native_compat.so (x86-64-v1: SSE2 baseline + Opus RTCD + runtime AVX-512F/AVX2/SSE2 ASM mixer)
 */

static void* g_backend_handle = NULL;

__attribute__((noinline))
static uint64_t read_xcr0_guarded(void) {
    uint32_t eax = 0, edx = 0;
    __asm__ volatile(".byte 0x0f, 0x01, 0xd0" : "=a"(eax), "=d"(edx) : "c"(0)); /* xgetbv */
    return ((uint64_t)edx << 32) | (uint64_t)eax;
}

typedef struct cpu_isa_caps {
    int has_v3_avx2;
    int has_v4_avx512;
} cpu_isa_caps;

static cpu_isa_caps detect_cpu_caps(void) {
    cpu_isa_caps caps = {0, 0};
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;

    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx) || eax < 7) {
        return caps;
    }

    __get_cpuid(1, &eax, &ebx, &ecx, &edx);
    const int has_fma     = (ecx & (1u << 12)) != 0;
    const int has_sse42   = (ecx & (1u << 20)) != 0;
    const int has_movbe   = (ecx & (1u << 22)) != 0;
    const int has_popcnt  = (ecx & (1u << 23)) != 0;
    const int has_osxsave = (ecx & (1u << 27)) != 0;
    const int has_avx     = (ecx & (1u << 28)) != 0;
    const int has_f16c    = (ecx & (1u << 29)) != 0;

    if (!has_osxsave || !has_avx || !has_fma || !has_sse42 || !has_movbe || !has_popcnt || !has_f16c) {
        return caps;
    }

    const uint64_t xcr0 = read_xcr0_guarded();
    const int os_ymm = (xcr0 & 0x6ull) == 0x6ull;
    const int os_zmm = (xcr0 & 0xE6ull) == 0xE6ull;
    if (!os_ymm) {
        return caps;
    }

    /* Check LZCNT (leaf 0x80000001 ECX bit 5) required by x86-64-v3 */
    int has_lzcnt = 0;
    if (__get_cpuid(0x80000000u, &eax, &ebx, &ecx, &edx) && eax >= 0x80000001u) {
        __get_cpuid(0x80000001u, &eax, &ebx, &ecx, &edx);
        has_lzcnt = (ecx & (1u << 5)) != 0;
    }
    if (!has_lzcnt) {
        return caps;
    }

    __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx);
    const int has_bmi1     = (ebx & (1u << 3))  != 0;
    const int has_avx2     = (ebx & (1u << 5))  != 0;
    const int has_bmi2     = (ebx & (1u << 8))  != 0;
    const int has_avx512f  = (ebx & (1u << 16)) != 0;
    const int has_avx512dq = (ebx & (1u << 17)) != 0;
    const int has_avx512cd = (ebx & (1u << 28)) != 0;
    const int has_avx512bw = (ebx & (1u << 30)) != 0;
    const int has_avx512vl = (ebx & (1u << 31)) != 0;

    if (has_bmi1 && has_bmi2 && has_avx2) {
        caps.has_v3_avx2 = 1;
        if (os_zmm && has_avx512f && has_avx512dq && has_avx512cd && has_avx512bw && has_avx512vl) {
            caps.has_v4_avx512 = 1;
        }
    }
    return caps;
}

static void read_config_native_isa(const char* dir, char* out, size_t out_sz) {
    char cfg_path[PATH_MAX];
    if (snprintf(cfg_path, sizeof(cfg_path), "%s/audio_native.json", dir) >= (int)sizeof(cfg_path)) {
        return;
    }
    FILE* f = fopen(cfg_path, "rb");
    if (!f) {
        return;
    }
    char buf[8192];
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    const char* key = strstr(buf, "\"native_isa\"");
    if (!key) return;
    const char* colon = strchr(key + 12, ':');
    if (!colon) return;
    const char* p = colon + 1;
    while (*p && isspace((unsigned char)*p)) ++p;
    if (*p != '"') return;
    ++p;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < out_sz) {
        out[i++] = (char)tolower((unsigned char)*p++);
    }
    out[i] = '\0';
}

static void* try_load_tier(const char* dir, const char* tier) {
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/backends/audio_native_%s.so", dir, tier) >= (int)sizeof(path)) {
        return NULL;
    }
    void* h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        fprintf(stderr, "[audio_native_loader] dlopen(%s) failed: %s\n", path, dlerror());
    }
    return h;
}

__attribute__((destructor))
static void loader_on_dlclose(void) {
    if (g_backend_handle) {
        dlclose(g_backend_handle);
        g_backend_handle = NULL;
    }
}

SW_API int32_t sw_extension_init(const sw_init_context* ctx) {
    if (!ctx || !ctx->core) {
        return SW_E_INVALID_ARG;
    }

    Dl_info dli;
    if (dladdr((const void*)&sw_extension_init, &dli) == 0 || !dli.dli_fname) {
        fprintf(stderr, "[audio_native_loader] dladdr failed to locate loader directory\n");
        return SW_E_FAILED;
    }

    char dir[PATH_MAX];
    strncpy(dir, dli.dli_fname, sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = '\0';
    char* slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
    } else {
        strcpy(dir, ".");
    }

    const cpu_isa_caps caps = detect_cpu_caps();

    char desired[32] = "auto";
    const char* env_isa = getenv("AUDIO_NATIVE_ISA");
    if (env_isa && env_isa[0] != '\0') {
        size_t i = 0;
        while (env_isa[i] && i + 1 < sizeof(desired)) {
            desired[i] = (char)tolower((unsigned char)env_isa[i]);
            ++i;
        }
        desired[i] = '\0';
    } else {
        read_config_native_isa(dir, desired, sizeof(desired));
    }

    const char* chosen = NULL;
    void* handle = NULL;

    if (strcmp(desired, "compat") == 0) {
        chosen = "compat";
        handle = try_load_tier(dir, "compat");
    } else if (strcmp(desired, "avx2") == 0) {
        if (!caps.has_v3_avx2) {
            fprintf(stderr, "[audio_native_loader] Requested avx2 (x86-64-v3) unsupported on this CPU; refusing to load to avoid SIGILL\n");
            return SW_E_FAILED;
        }
        chosen = "avx2";
        handle = try_load_tier(dir, "avx2");
    } else {
        /* auto: prefer x86-64-v3 (avx2) when supported (Opus 1.5.2 is AVX2-native while
         * the ASM mixer still dispatches AVX-512F at runtime!), else compat (SSE2-only CPUs). */
        if (caps.has_v3_avx2) {
            chosen = "avx2";
            handle = try_load_tier(dir, "avx2");
        }
        if (!handle) {
            chosen = "compat";
            handle = try_load_tier(dir, "compat");
        }
    }

    if (!handle) {
        fprintf(stderr, "[audio_native_loader] Failed to load any native audio backend under %s/backends/\n", dir);
        return SW_E_FAILED;
    }

    sw_extension_init_fn backend_init = (sw_extension_init_fn)dlsym(handle, "sw_extension_init");
    if (!backend_init) {
        fprintf(stderr, "[audio_native_loader] Backend '%s' missing sw_extension_init\n", chosen);
        dlclose(handle);
        return SW_E_FAILED;
    }

    printf("[audio_native_loader] CPU caps: v3_avx2=%d v4_avx512=%d desired=%s -> loading backend '%s'\n",
           caps.has_v3_avx2, caps.has_v4_avx512, desired, chosen);
    fflush(stdout);

    g_backend_handle = handle;
    const int32_t rc = backend_init(ctx);
    if (rc != SW_OK) {
        dlclose(handle);
        g_backend_handle = NULL;
    }
    return rc;
}
