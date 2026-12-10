# SwiftlyS2 Native C++/x86-64 ASM Audio Extension (`audio_native`)

Self-contained native C++20 / x86-64 ASM SwiftlyS2 extension bundled directly inside the `Audio` plugin (`Audio/resources/extensions/audio_native/`) and loaded automatically via `Core.Extension.LoadFromPath` / `UnloadFromPath`.

## Key Highlights
- **Zero symbol leakage**: Statically linked hidden **libopus 1.5.2** and **libprotobuf-lite 3.21.8** (`_GLIBCXX_USE_CXX11_ABI=0`, `-fvisibility=hidden`, `-Wl,--exclude-libs,ALL`, `-Wl,--version-script=exports.map`, `-Wl,-Bsymbolic`). Only `sw_extension_init` is exported.
- **Zero-allocation hand-written protobuf wire encoder**: Directly encodes `CSVCMsg_VoiceData` / `CMsgVoiceAudio` wire bytes onto the stack and populates Valve's `CNetMessage::AsProto()` via `MessageLite::ParsePartialFromArray` (no `protoc` codegen required).
- **Runtime ISA auto-detection & low-end CPU safety**: Universal x86-64-v1 SSE2-only loader (`audio_native.so`) checks `CPUID` + `XCR0` at runtime and loads the optimal backend (`avx2` -> `compat`), with 4-tier runtime ASM mixer dispatch (`avx512f` / `avx2` / `sse2` / `scalar`).
- **Independent Opus controls**: Configured directly by the C# `Audio` plugin via `OpusComplexity` (`0..10`, default `10`) and `OpusLowDelay` (`true` = `OPUS_APPLICATION_RESTRICTED_LOWDELAY`, `false` = `OPUS_APPLICATION_AUDIO`).

## Bundled Deployment Layout
Bundled automatically inside the plugin at `Audio/resources/extensions/audio_native/`:
```text
resources/extensions/audio_native/
├── audio_native.so                   # Universal x86-64-v1 (SSE2-only) CPUID/XCR0 loader
├── audio_native.json                 # Optional defaults (opus_complexity, opus_low_delay, native_isa)
└── backends/
    ├── audio_native_compat.so        # x86-64-v1 baseline + Opus RTCD + AVX512/AVX2/SSE2/Scalar ASM mixer
    └── audio_native_avx2.so          # AVX2+FMA+BMI2 (x86-64-v3) + PRESUME_AVX2 libopus 1.5.2 + AVX512/AVX2/SSE2/Scalar ASM mixer
```

## Build & Verification
```sh
# 1. Download & build hidden static libprotobuf-lite.a (3.21.8) and 2-tier static libopus 1.5.2
bash AudioNative/scripts/build_deps.sh

# 2. Configure & build universal loader + compat/avx2 backends + unit tests
cmake -S AudioNative -B AudioNative/build -DCMAKE_BUILD_TYPE=Release
cmake --build AudioNative/build -j"$(nproc)"

# 3. Strict ELF symbol isolation (zero opus/celt/silk/protobuf leakage) & low-end CPU ISA purity gate
bash AudioNative/scripts/verify_elf_and_isa.sh AudioNative/build/dist

# 4. Run native unit tests (wire-format round-trip, static libopus 1.5.2, ASM mixer parity, loader auto-detect)
ctest --test-dir AudioNative/build --output-on-failure
```

## Environment Overrides
- `AUDIO_NATIVE_ISA=auto|compat|avx2` — override backend tier selected by the loader.
- `AUDIO_FORCE_MIXER_ISA=auto|scalar|sse2|avx2|avx512` — override runtime ASM mixer tier.
