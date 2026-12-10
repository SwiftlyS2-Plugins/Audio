# SwiftlyS2 Native C++/SIMD Audio Extension (`audio_native`)

Cross-platform (Linux x86-64 & Windows x86-64) native C++20 / SIMD SwiftlyS2 extension bundled directly inside the `Audio` plugin (`Audio/resources/extensions/audio_native/`) and loaded automatically via `Core.Extension.LoadFromPath` / `UnloadFromPath`.

## Key Highlights
- **Official Source 2 SDK headers**: Built directly against `alliedmodders/s2sdk` (`cs2` branch) with zero `libtier0.so` / `tier0.dll` dynamic linkage.
- **Zero symbol leakage**: Statically linked hidden **libopus 1.5.2** and **libprotobuf-lite 3.21.8** (Linux: `_GLIBCXX_USE_CXX11_ABI=0`, `-static-libstdc++ -static-libgcc`, `-fvisibility=hidden`, `-Wl,--exclude-libs,ALL`, `-Wl,--version-script=exports.map`, `-Wl,-Bsymbolic`; Windows: MSVC `/MT` static CRT, `KERNEL32.dll` only). Only `sw_extension_init` is exported.
- **Zero-allocation hand-written protobuf wire encoder**: Directly encodes `CSVCMsg_VoiceData` / `CMsgVoiceAudio` wire bytes onto the stack and populates Valve's `CNetMessage::AsProto()` via `MessageLite::ParsePartialFromArray` (no `protoc` codegen required).
- **Runtime ISA auto-detection & low-end CPU safety**: Universal x86-64-v1 SSE2-only loader (`audio_native.so` / `audio_native.dll`) checks `CPUID` + `XCR0` at runtime and loads the optimal backend (`avx2` -> `compat`), with 4-tier runtime SIMD mixer dispatch (`avx512f` / `avx2` / `sse2` / `scalar`; hand-written x86-64 ASM on Linux, per-ISA MSVC intrinsics on Windows).
- **Independent Opus controls**: Configured directly by the C# `Audio` plugin via `OpusComplexity` (`0..10`, default `10`) and `OpusLowDelay` (`true` = `OPUS_APPLICATION_RESTRICTED_LOWDELAY`, `false` = `OPUS_APPLICATION_AUDIO`).

## Bundled Deployment Layout
Bundled automatically inside the plugin at `Audio/resources/extensions/audio_native/`:
```text
resources/extensions/audio_native/
├── audio_native.so                   # Linux universal x86-64-v1 (SSE2-only) CPUID/XCR0 loader
├── audio_native.dll                  # Windows universal x86-64-v1 (SSE2-only) CPUID/XCR0 loader
└── backends/
    ├── audio_native_compat.so        # Linux x86-64-v1 baseline + Opus RTCD + AVX512/AVX2/SSE2/Scalar ASM mixer
    ├── audio_native_avx2.so          # Linux AVX2+FMA+BMI2 (x86-64-v3) + PRESUME_AVX2 libopus 1.5.2 + ASM mixer
    ├── audio_native_compat.dll       # Windows x86-64-v1 baseline + Opus RTCD + AVX512/AVX2/SSE2/Scalar SIMD mixer
    └── audio_native_avx2.dll         # Windows /arch:AVX2 + PRESUME_AVX2 libopus 1.5.2 + SIMD mixer
```

## Build & Verification

### Linux (x86-64)
```sh
# 1. Clone alliedmodders/s2sdk (cs2) & build static hidden libprotobuf-lite.a (3.21.8) + 2-tier libopus 1.5.2
bash AudioNative/scripts/build_deps.sh

# 2. Configure & build universal loader + compat/avx2 backends + unit tests
cmake -S AudioNative -B AudioNative/build -DCMAKE_BUILD_TYPE=Release
cmake --build AudioNative/build -j"$(nproc)"

# 3. Strict ELF symbol isolation (zero opus/celt/silk/protobuf leakage) & low-end CPU ISA purity gate
bash AudioNative/scripts/verify_elf_and_isa.sh AudioNative/build/dist

# 4. Run native unit tests (wire-format round-trip, static libopus 1.5.2, ASM mixer parity, loader auto-detect)
ctest --test-dir AudioNative/build --output-on-failure
```

### Windows (MSVC x64 /MT)
```powershell
# 1. Clone alliedmodders/s2sdk (cs2) & build static /MT libprotobuf-lite.lib (3.21.8) + 2-tier opus.lib 1.5.2
.\AudioNative\scripts\build_deps.ps1

# 2. Configure & build universal loader + compat/avx2 backends + unit tests
cmake -S AudioNative -B AudioNative/build -A x64
cmake --build AudioNative/build --config Release --parallel

# 3. Strict PE symbol isolation (only sw_extension_init exported, KERNEL32.dll only)
.\AudioNative\scripts\verify_pe_and_isa.ps1 -DistDir AudioNative/build/dist

# 4. Run native unit tests
ctest --test-dir AudioNative/build -C Release --output-on-failure
```

## Environment Overrides
- `AUDIO_NATIVE_ISA=auto|compat|avx2` — override backend tier selected by the loader.
- `AUDIO_FORCE_MIXER_ISA=auto|scalar|sse2|avx2|avx512` — override runtime SIMD/ASM mixer tier.
