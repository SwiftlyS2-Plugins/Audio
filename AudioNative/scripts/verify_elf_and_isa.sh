#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="${1:-${ROOT_DIR}/build/dist}"

SOS=(
    "${DIST_DIR}/audio_native.so"
    "${DIST_DIR}/backends/audio_native_compat.so"
    "${DIST_DIR}/backends/audio_native_avx2.so"
)

echo "=== 1. ELF Symbol Isolation & Linkage Gate ==="
for so in "${SOS[@]}"; do
    echo "-- Auditing ${so} ($(stat -c%s "${so}") bytes)"
    if [[ ! -f "${so}" ]]; then
        echo "FAIL: missing ${so}" >&2
        exit 1
    fi

    # 1a. Zero external libopus.so or libprotobuf.so linkage
    if readelf -d "${so}" | grep -iE 'opus|protobuf'; then
        echo "FAIL: external libopus/libprotobuf linkage found in ${so}" >&2
        exit 1
    fi

    # 1b. Zero opus/celt/silk/protobuf dynamic symbols
    if nm -D "${so}" | grep -iE 'opus|celt|silk|protobuf'; then
        echo "FAIL: dynamic opus/celt/silk/protobuf symbol leaked in ${so}" >&2
        exit 1
    fi

    # 1c. Zero opus/celt/silk/protobuf dynamic relocations
    if readelf -rW "${so}" | grep -iE 'opus|celt|silk|protobuf'; then
        echo "FAIL: dynamic opus/celt/silk/protobuf relocation found in ${so}" >&2
        exit 1
    fi

    # 1d. Only sw_extension_init exported
    exported="$(nm -D --defined-only "${so}" | awk '{print $3}')"
    if [[ "${exported}" != "sw_extension_init" ]]; then
        echo "FAIL: unexpected exported symbols in ${so}: ${exported}" >&2
        exit 1
    fi

    # 1e. Non-executable GNU_STACK
    if ! readelf -lW "${so}" | grep -E 'GNU_STACK.*RW ' >/dev/null; then
        echo "FAIL: executable stack in ${so}" >&2
        exit 1
    fi
done
echo "[PASS] All 3 ELF binaries have ZERO opus/celt/silk/protobuf dynsyms, relocs, or external linkage; only sw_extension_init exported."

# Post-SSE2 instruction regex (SSE3/SSSE3/SSE4.1/SSE4.2/AVX/AVX2/FMA/BMI/POPCNT/LZCNT/MOVBE/F16C/AVX-512)
# Note: pminub/pmaxub/pminsw/pmaxsw are SSE2; pminsb/pminsd/pminud/pmaxsb/pmaxsd/pmaxud are SSE4.1.
# Note: GCC intentionally encodes non-zero __builtin_ctz as "f3 0f bc" (rep bsf / tzcnt), which executes
# as standard BSF on pre-BMI1 CPUs without SIGILL (identical result for non-zero operands).
POST_SSE2_RE='[[:space:]](v[a-z0-9]+|pblend[a-z]*|blendv?p[sd]|pmaxs[bd]|pmaxud|pmins[bd]|pminud|pmulld|pmuldq|round[ps][sd]|dpps|dppd|extractps|insertps|pinsr[bdq]|pextr[bdq]|ptest|movntdqa|mpsadbw|phminposuw|pmov[sz]x[bw][dwq]|packusdw|pcmpeqq|pcmpgtq|pcmp[ie]str[im]|crc32|popcnt|lzcnt|andn|bextr|blsi|blsmsk|blsr|bzhi|mulx|pdep|pext|rorx|sarx|shlx|shrx|movbe|pshufb|phadd[wd]|phsub[wd]|pmaddubsw|pmulhrsw|psign[bwd]|palignr|pabs[bwd]|haddp[sd]|hsubp[sd]|addsubp[sd]|movddup|movshdup|movsldup|lddqu|fisttp|monitor|mwait|rdtscp)[[:space:]]'

echo "=== 2. Low-End CPU ISA Purity Gate (audio_native.so loader) ==="
loader_bad="$(objdump -d "${DIST_DIR}/audio_native.so" | awk -v re="${POST_SSE2_RE}" '
    /^[0-9a-f]+ <.*>:/ { fn=$2 }
    $0 ~ re { print fn, $0 }
')"
if [[ -n "${loader_bad}" ]]; then
    echo "FAIL: post-SSE2 instruction found in loader audio_native.so:" >&2
    echo "${loader_bad}" | head -n 30 >&2
    exit 1
fi
echo "[PASS] Universal loader audio_native.so has ZERO post-SSE2 instructions."

echo "=== 3. Low-End CPU ISA Purity Gate (audio_native_compat.so) ==="
# Only CPUID+XCR0 guarded functions (mixer avx2/avx512 kernels + libopus RTCD *_sse4_1/*_avx2/*_avx functions) may use post-SSE2!
compat_bad="$(objdump -d "${DIST_DIR}/backends/audio_native_compat.so" | awk -v re="${POST_SSE2_RE}" '
    /^[0-9a-f]+ <.*>:/ { fn=$2 }
    $0 ~ re {
        if (fn ~ /_(avx512|avx2|avx|sse4_1)[>.]/ || fn ~ /audio_mix_.*_(avx2|avx512)>/ || fn ~ /_sse4_1>/ || fn ~ /_avx2>/ || fn ~ /_avx>/) {
            next
        }
        print fn, $0
    }
')"
if [[ -n "${compat_bad}" ]]; then
    echo "FAIL: unguarded post-SSE2 instruction found in audio_native_compat.so:" >&2
    echo "${compat_bad}" | head -n 40 >&2
    exit 1
fi
echo "[PASS] audio_native_compat.so has ZERO post-SSE2 instructions outside CPUID/XCR0-guarded SIMD functions."

echo "=== ALL ELF & ISA GATES PASSED ==="
