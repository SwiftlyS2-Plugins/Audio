#!/usr/bin/env bash
# Builds a minimal, pure-audio, zero-external-dependency FFmpeg CLI executable
# for bundling inside the SwiftlyS2 Audio plugin.
#
# Usage:
#   bash scripts/build_ffmpeg.sh [linux|windows] [output_binary_path]
#
# Defaults:
#   target = linux
#   output = Audio/resources/natives/ffmpeg (linux) or ffmpeg.exe (windows)
#
# Features:
#   - Audio-only demuxers, parsers, and built-in decoders (MP3, AAC/M4A/MP4, Opus,
#     Vorbis/OGG, FLAC, ALAC, WAV/PCM, AIFF, CAF, WebM/MKV, WMA, AC3/EAC3, DTS,
#     AMR, APE, WavPack, TTA, Musepack, ADPCM).
#   - Output limited to pcm_f32le / f32le via swresample + minimal audio filtergraph.
#   - Local file + pipe protocols only (no network/TLS — C# HttpClient handles URLs).
#   - --disable-autodetect ensures zero accidental linkage to system zlib/bz2/lzma/etc.
#   - On Linux: uses musl-gcc -static if available (100% glibc-independent), else gcc.
#   - On Windows: cross-compiles via x86_64-w64-mingw32-gcc -static (zero DLL deps).
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARGET="${1:-linux}"
FFMPEG_VER="${FFMPEG_VER:-7.1.1}"
WORK_DIR="${FFMPEG_WORK_DIR:-${ROOT_DIR}/build/ffmpeg}"
SRC_DIR="${WORK_DIR}/ffmpeg-${FFMPEG_VER}"
JOBS="${JOBS:-$(nproc)}"

if [[ "${TARGET}" == "linux" ]]; then
    OUT_BIN="${2:-${ROOT_DIR}/Audio/resources/natives/ffmpeg}"
elif [[ "${TARGET}" == "windows" ]]; then
    OUT_BIN="${2:-${ROOT_DIR}/Audio/resources/natives/ffmpeg.exe}"
else
    echo "Usage: $0 [linux|windows] [output_path]" >&2
    exit 1
fi

mkdir -p "${WORK_DIR}" "$(dirname "${OUT_BIN}")"

# 1. Fetch FFmpeg source tarball if not cached
if [[ ! -f "${SRC_DIR}/configure" ]]; then
    TARBALL="${WORK_DIR}/ffmpeg-${FFMPEG_VER}.tar.xz"
    echo "=== Downloading FFmpeg ${FFMPEG_VER} ==="
    curl -fL "https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VER}.tar.xz" -o "${TARBALL}"
    tar -xJf "${TARBALL}" -C "${WORK_DIR}"
    rm -f "${TARBALL}"
fi

BUILD_DIR="${WORK_DIR}/build-${TARGET}"
rm -rf "${BUILD_DIR}"
mkdir -p "${BUILD_DIR}"

# 2. Shared pure-audio stripped configure flags
COMMON_FLAGS=(
    --disable-everything
    --disable-all
    --disable-doc
    --disable-htmlpages
    --disable-manpages
    --disable-podpages
    --disable-txtpages
    --disable-ffplay
    --disable-ffprobe
    --disable-network
    --disable-autodetect
    --disable-iconv
    --disable-debug
    --disable-shared
    --enable-static
    --enable-ffmpeg
    --enable-avcodec
    --enable-avformat
    --enable-avutil
    --enable-swresample
    --enable-avfilter
    --enable-pic
    --enable-small

    # Protocols: file & pipe only (C# HttpClient handles HTTP/HTTPS)
    --enable-protocol=file,pipe

    # Demuxers: major audio & audio-bearing container formats
    --enable-demuxer=mp3,wav,flac,ogg,mov,matroska,aac,aiff,caf,au,amr,asf,ac3,eac3,dts,ape,wv,tta,mpc,mpc8,pcm_f32le,pcm_f32be,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s32le,pcm_u8

    # Parsers for framed audio streams
    --enable-parser=mpegaudio,aac,aac_latm,opus,vorbis,flac,ac3,dca

    # Built-in audio decoders (zero external codec library dependencies)
    --enable-decoder=mp3,mp3float,mp2,mp2float,mp1,mp1float,aac,aac_fixed,aac_latm,opus,vorbis,flac,alac,wmav1,wmav2,wmapro,ac3,eac3,dca,amrnb,amrwb,ape,wavpack,tta,musepack7,musepack8,adpcm_ms,adpcm_ima_wav,adpcm_ima_qt,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_s32be,pcm_u8,pcm_s8,pcm_f32le,pcm_f32be,pcm_f64le,pcm_f64be,pcm_alaw,pcm_mulaw

    # Output encoder & muxer: 48 kHz mono float32 PCM only
    --enable-encoder=pcm_f32le
    --enable-muxer=pcm_f32le

    # Minimal audio filtergraph needed for -ac 1 -ar 48000 -f f32le
    --enable-filter=abuffer,abuffersink,aformat,aresample,anull,pan,volume
)

# Enable x86-64 SIMD assembly (runtime CPUID-dispatched) when nasm or yasm is installed
if command -v nasm >/dev/null 2>&1 || command -v yasm >/dev/null 2>&1; then
    COMMON_FLAGS+=(--enable-x86asm)
else
    echo "[WARN] Neither nasm nor yasm found; building FFmpeg without x86asm (CI installs nasm)."
    COMMON_FLAGS+=(--disable-x86asm)
fi

TARGET_FLAGS=()
STRIP_BIN="strip"
BIN_NAME="ffmpeg"

if [[ "${TARGET}" == "linux" ]]; then
    if command -v musl-gcc >/dev/null 2>&1 && [[ "${FFMPEG_NO_MUSL:-0}" != "1" ]]; then
        echo "=== Configuring Linux x86_64 static FFmpeg (musl-gcc) ==="
        TARGET_FLAGS+=(
            --arch=x86_64
            --target-os=linux
            --cc=musl-gcc
            --extra-cflags="-O2 -ffunction-sections -fdata-sections"
            --extra-ldflags="-static -Wl,--gc-sections"
        )
    else
        echo "=== Configuring Linux x86_64 FFmpeg (gcc, zero extra shared libs) ==="
        TARGET_FLAGS+=(
            --arch=x86_64
            --target-os=linux
            --extra-cflags="-O2 -ffunction-sections -fdata-sections"
            --extra-ldflags="-Wl,--gc-sections"
        )
    fi
elif [[ "${TARGET}" == "windows" ]]; then
    echo "=== Configuring Windows x86_64 static FFmpeg (mingw-w64) ==="
    BIN_NAME="ffmpeg.exe"
    STRIP_BIN="x86_64-w64-mingw32-strip"
    TARGET_FLAGS+=(
        --arch=x86_64
        --target-os=mingw32
        --cross-prefix=x86_64-w64-mingw32-
        --pkg-config=false
        --extra-cflags="-O2 -ffunction-sections -fdata-sections"
        --extra-ldflags="-static -Wl,--gc-sections"
    )
fi

(
    cd "${BUILD_DIR}"
    "${SRC_DIR}/configure" "${COMMON_FLAGS[@]}" "${TARGET_FLAGS[@]}"
    make -j"${JOBS}" "${BIN_NAME}"
)

cp "${BUILD_DIR}/${BIN_NAME}" "${OUT_BIN}"
"${STRIP_BIN}" --strip-all "${OUT_BIN}"
chmod 755 "${OUT_BIN}"

echo "=== Built ${OUT_BIN} ($(stat -c%s "${OUT_BIN}") bytes) ==="
if [[ "${TARGET}" == "linux" ]]; then
    echo "--- Linux dynamic deps ---"
    ldd "${OUT_BIN}" || true
elif [[ "${TARGET}" == "windows" ]]; then
    echo "--- Windows DLL imports ---"
    x86_64-w64-mingw32-objdump -p "${OUT_BIN}" | grep "DLL Name:" || true
fi
