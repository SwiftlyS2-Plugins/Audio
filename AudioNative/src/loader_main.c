#ifndef _WIN32
#define _GNU_SOURCE
#endif

#include <swiftlys2/sw_extension.h>

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <intrin.h>
#include <wchar.h>
#else
#include <cpuid.h>
#include <dlfcn.h>
#include <limits.h>
#endif

/*
 * Universal x86-64-v1 (SSE2-only) SwiftlyS2 extension loader for audio_native.
 * Compiled strictly at SSE2 baseline so it can NEVER execute a post-SSE2
 * instruction on low-end CPUs.
 *
 * Inspects CPUID + OS XCR0 (xgetbv(0)) and loads the optimal sibling backend:
 *   backends/audio_native_avx2.{so,dll}   (x86-64-v3: AVX2+FMA+BMI2; runtime AVX-512F SIMD mixer)
 *   backends/audio_native_compat.{so,dll} (x86-64-v1: SSE2 baseline + Opus RTCD + runtime AVX-512F/AVX2/SSE2 mixer)
 */

#ifdef _WIN32
static HMODULE g_backend_handle = NULL;
#else
static void* g_backend_handle = NULL;
#endif

#ifdef _MSC_VER
__declspec(noinline)
static uint64_t read_xcr0_guarded(void) {
    return _xgetbv(0);
}
#else
__attribute__((noinline))
static uint64_t read_xcr0_guarded(void) {
    uint32_t eax = 0, edx = 0;
    __asm__ volatile(".byte 0x0f, 0x01, 0xd0" : "=a"(eax), "=d"(edx) : "c"(0)); /* xgetbv */
    return ((uint64_t)edx << 32) | (uint64_t)eax;
}
#endif

typedef struct cpu_isa_caps {
    int has_v3_avx2;
} cpu_isa_caps;

static cpu_isa_caps detect_cpu_caps(void) {
    cpu_isa_caps caps = {0};
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;

#ifdef _MSC_VER
    int regs[4] = {0, 0, 0, 0};
    __cpuid(regs, 0);
    eax = (unsigned int)regs[0];
    if (eax < 7) {
        return caps;
    }

    __cpuid(regs, 1);
    ecx = (unsigned int)regs[2];
#else
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx) || eax < 7) {
        return caps;
    }
    __get_cpuid(1, &eax, &ebx, &ecx, &edx);
#endif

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
    if (!os_ymm) {
        return caps;
    }

    /* Check LZCNT (leaf 0x80000001 ECX bit 5) required by x86-64-v3 */
    int has_lzcnt = 0;
#ifdef _MSC_VER
    __cpuid(regs, (int)0x80000000u);
    if ((unsigned int)regs[0] >= 0x80000001u) {
        __cpuid(regs, (int)0x80000001u);
        has_lzcnt = (((unsigned int)regs[2]) & (1u << 5)) != 0;
    }
#else
    if (__get_cpuid(0x80000000u, &eax, &ebx, &ecx, &edx) && eax >= 0x80000001u) {
        __get_cpuid(0x80000001u, &eax, &ebx, &ecx, &edx);
        has_lzcnt = (ecx & (1u << 5)) != 0;
    }
#endif
    if (!has_lzcnt) {
        return caps;
    }

#ifdef _MSC_VER
    __cpuidex(regs, 7, 0);
    ebx = (unsigned int)regs[1];
#else
    __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx);
#endif
    const int has_bmi1 = (ebx & (1u << 3)) != 0;
    const int has_avx2 = (ebx & (1u << 5)) != 0;
    const int has_bmi2 = (ebx & (1u << 8)) != 0;

    if (has_bmi1 && has_bmi2 && has_avx2) {
        caps.has_v3_avx2 = 1;
    }
    return caps;
}

#ifdef _WIN32

static HMODULE try_load_tier_win(const wchar_t* dir, const char* tier) {
    wchar_t path[4096];
    if (swprintf(path, sizeof(path) / sizeof(path[0]), L"%ls\\backends\\audio_native_%hs.dll", dir, tier) < 0) {
        return NULL;
    }
    HMODULE h = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) {
        fprintf(stderr, "[audio_native_loader] LoadLibraryExW(%ls) failed: err=%lu\n",
                path, (unsigned long)GetLastError());
    }
    return h;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    (void)hinstDLL;
    if (fdwReason == DLL_PROCESS_DETACH && lpvReserved == NULL) {
        /* Explicit FreeLibrary (e.g. SwiftlyS2 unload / hot-reload).
         * Backend unload callback has already joined all threads before FreeLibrary runs. */
        if (g_backend_handle) {
            FreeLibrary(g_backend_handle);
            g_backend_handle = NULL;
        }
    }
    return TRUE;
}

#else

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

#endif

SW_API int32_t sw_extension_init(const sw_init_context* ctx) {
    if (!ctx || !ctx->core) {
        return SW_E_INVALID_ARG;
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
    }

    const char* chosen = NULL;

#ifdef _WIN32
    HMODULE h_self = NULL;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCWSTR)&sw_extension_init,
            &h_self) || !h_self)
    {
        fprintf(stderr, "[audio_native_loader] GetModuleHandleExW failed to locate loader directory\n");
        return SW_E_FAILED;
    }

    wchar_t dir[4096];
    const DWORD len = GetModuleFileNameW(h_self, dir, (DWORD)(sizeof(dir) / sizeof(dir[0])));
    if (len == 0 || len >= (DWORD)(sizeof(dir) / sizeof(dir[0]))) {
        fprintf(stderr, "[audio_native_loader] GetModuleFileNameW failed\n");
        return SW_E_FAILED;
    }
    wchar_t* sep = wcsrchr(dir, L'\\');
    wchar_t* sep2 = wcsrchr(dir, L'/');
    if (sep2 && (!sep || sep2 > sep)) {
        sep = sep2;
    }
    if (sep) {
        *sep = L'\0';
    } else {
        wcscpy(dir, L".");
    }

    HMODULE handle = NULL;
    if (strcmp(desired, "compat") == 0) {
        chosen = "compat";
        handle = try_load_tier_win(dir, "compat");
    } else if (strcmp(desired, "avx2") == 0) {
        if (!caps.has_v3_avx2) {
            fprintf(stderr, "[audio_native_loader] Requested avx2 (x86-64-v3) unsupported on this CPU; refusing to load to avoid illegal instruction\n");
            return SW_E_FAILED;
        }
        chosen = "avx2";
        handle = try_load_tier_win(dir, "avx2");
    } else {
        if (caps.has_v3_avx2) {
            chosen = "avx2";
            handle = try_load_tier_win(dir, "avx2");
        }
        if (!handle) {
            chosen = "compat";
            handle = try_load_tier_win(dir, "compat");
        }
    }

    if (!handle) {
        fprintf(stderr, "[audio_native_loader] Failed to load any native audio backend under %ls\\backends\\\n", dir);
        return SW_E_FAILED;
    }

    sw_extension_init_fn backend_init = (sw_extension_init_fn)(void*)GetProcAddress(handle, "sw_extension_init");
    if (!backend_init) {
        fprintf(stderr, "[audio_native_loader] Backend '%s' missing sw_extension_init\n", chosen);
        FreeLibrary(handle);
        return SW_E_FAILED;
    }

    printf("[audio_native_loader] CPU caps: v3_avx2=%d desired=%s -> loading backend '%s'\n",
           caps.has_v3_avx2, desired, chosen);
    fflush(stdout);

    g_backend_handle = handle;
    const int32_t rc = backend_init(ctx);
    if (rc != SW_OK) {
        FreeLibrary(handle);
        g_backend_handle = NULL;
    }
    return rc;
#else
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

    printf("[audio_native_loader] CPU caps: v3_avx2=%d desired=%s -> loading backend '%s'\n",
           caps.has_v3_avx2, desired, chosen);
    fflush(stdout);

    g_backend_handle = handle;
    const int32_t rc = backend_init(ctx);
    if (rc != SW_OK) {
        dlclose(handle);
        g_backend_handle = NULL;
    }
    return rc;
#endif
}
