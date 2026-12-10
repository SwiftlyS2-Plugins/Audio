#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
THIRD_PARTY="${ROOT_DIR}/third_party"
BUILD_ROOT="${ROOT_DIR}/build/deps"
JOBS="$(nproc)"

OPUS_VER="1.5.2"
OPUS_SRC="${OPUS_SRC:-${THIRD_PARTY}/opus-${OPUS_VER}}"
PROTOBUF_VER="3.21.8"
PROTOBUF_SRC="${PROTOBUF_SRC:-${THIRD_PARTY}/protobuf-${PROTOBUF_VER}}"
S2SDK_SRC="${S2SDK_SRC:-${THIRD_PARTY}/s2sdk}"

mkdir -p "${THIRD_PARTY}" "${BUILD_ROOT}"

# --- 0. Obtain alliedmodders/s2sdk (cs2 branch) headers if not already present ---
if [[ ! -f "${S2SDK_SRC}/public/networksystem/inetworkmessages.h" ]]; then
    echo "=== Cloning alliedmodders/s2sdk (cs2) ==="
    rm -rf "${S2SDK_SRC}"
    git clone --depth 1 --branch cs2 https://github.com/alliedmodders/s2sdk.git "${S2SDK_SRC}"
fi

# --- 1. Obtain opus-1.5.2 source if not already present ---
if [[ ! -f "${OPUS_SRC}/CMakeLists.txt" ]]; then
    echo "=== Downloading opus-${OPUS_VER} ==="
    curl -fL "https://downloads.xiph.org/releases/opus/opus-${OPUS_VER}.tar.gz" -o "${THIRD_PARTY}/opus-${OPUS_VER}.tar.gz"
    tar -xzf "${THIRD_PARTY}/opus-${OPUS_VER}.tar.gz" -C "${THIRD_PARTY}"
    rm -f "${THIRD_PARTY}/opus-${OPUS_VER}.tar.gz"
fi

# --- 2. Obtain protobuf-3.21.8 source if not already present ---
if [[ ! -f "${PROTOBUF_SRC}/CMakeLists.txt" && ! -f "${PROTOBUF_SRC}/cmake/CMakeLists.txt" ]]; then
    echo "=== Downloading protobuf-cpp-${PROTOBUF_VER} ==="
    curl -fL "https://github.com/protocolbuffers/protobuf/releases/download/v21.8/protobuf-cpp-${PROTOBUF_VER}.tar.gz" -o "${THIRD_PARTY}/protobuf-${PROTOBUF_VER}.tar.gz"
    tar -xzf "${THIRD_PARTY}/protobuf-${PROTOBUF_VER}.tar.gz" -C "${THIRD_PARTY}"
    rm -f "${THIRD_PARTY}/protobuf-${PROTOBUF_VER}.tar.gz"
fi

PROTOBUF_CMAKE_DIR="${PROTOBUF_SRC}"
if [[ ! -f "${PROTOBUF_CMAKE_DIR}/CMakeLists.txt" && -f "${PROTOBUF_SRC}/cmake/CMakeLists.txt" ]]; then
    PROTOBUF_CMAKE_DIR="${PROTOBUF_SRC}/cmake"
fi

# --- 3. Build static hidden libprotobuf-lite.a (3.21.8, _GLIBCXX_USE_CXX11_ABI=0) ---
# Compiled strictly at x86-64-v1 baseline so it is safe across both compat and avx2 tiers
# and matches CS2 libengine2.so's protobuf 3.21.8 MessageLite vtable ABI exactly.
PB_LITE_BUILD="${BUILD_ROOT}/protobuf-lite"
COMPAT_FLAGS="-march=x86-64 -mtune=generic -mno-sse3 -mno-ssse3 -mno-sse4.1 -mno-sse4.2 -mno-avx -mno-avx2 -mno-fma -mno-bmi -mno-bmi2 -mno-popcnt -mno-lzcnt -mno-movbe -mno-f16c"
if [[ ! -f "${PB_LITE_BUILD}/libprotobuf-lite.a" ]]; then
    echo "=== Building static hidden libprotobuf-lite.a ${PROTOBUF_VER} (x86-64-v1, ABI=0) ==="
    cmake -S "${PROTOBUF_CMAKE_DIR}" -B "${PB_LITE_BUILD}" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DCMAKE_CXX_FLAGS="-O3 -fPIC -fvisibility=hidden -fvisibility-inlines-hidden -D_GLIBCXX_USE_CXX11_ABI=0 -ffunction-sections -fdata-sections ${COMPAT_FLAGS}" \
        -Dprotobuf_BUILD_TESTS=OFF \
        -Dprotobuf_BUILD_EXAMPLES=OFF \
        -Dprotobuf_BUILD_SHARED_LIBS=OFF \
        -Dprotobuf_BUILD_PROTOC_BINARIES=OFF \
        -Dprotobuf_WITH_ZLIB=OFF
    cmake --build "${PB_LITE_BUILD}" --target libprotobuf-lite -j"${JOBS}"
fi

# --- 4. Build static hidden libopus.a (1.5.2) for compat & avx2 tiers ---
HIDDEN_OPUS_FLAGS='-O3 -fPIC -fvisibility=hidden -DOPUS_EXPORT= -ffunction-sections -fdata-sections'

build_opus_tier() {
    local tier="$1"
    local cflags="$2"
    local presume_sse41="$3"
    local presume_avx2="$4"
    local bdir="${BUILD_ROOT}/opus/${tier}"

    if [[ -f "${bdir}/libopus.a" ]]; then
        echo "=== Skipping existing static libopus (${tier}) ==="
        return
    fi

    echo "=== Building static hidden libopus ${OPUS_VER} (${tier}) ==="
    cmake -S "${OPUS_SRC}" -B "${bdir}" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_FLAGS="${cflags}" \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DOPUS_BUILD_SHARED_LIBRARY=OFF \
        -DOPUS_BUILD_TESTING=OFF \
        -DOPUS_BUILD_PROGRAMS=OFF \
        -DOPUS_CUSTOM_MODES=OFF \
        -DOPUS_FIXED_POINT=OFF \
        -DOPUS_ENABLE_FLOAT_API=ON \
        -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF \
        -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF \
        -DOPUS_X86_MAY_HAVE_SSE=ON \
        -DOPUS_X86_MAY_HAVE_SSE2=ON \
        -DOPUS_X86_MAY_HAVE_SSE4_1=ON \
        -DOPUS_X86_MAY_HAVE_AVX2=ON \
        -DOPUS_X86_PRESUME_SSE=ON \
        -DOPUS_X86_PRESUME_SSE2=ON \
        -DOPUS_X86_PRESUME_SSE4_1="${presume_sse41}" \
        -DOPUS_X86_PRESUME_AVX2="${presume_avx2}"

    cmake --build "${bdir}" -j"${JOBS}"
}

AVX2_FLAGS="-march=x86-64 -msse4.2 -mpopcnt -mavx -mavx2 -mfma -mbmi -mbmi2 -mf16c -mlzcnt -mmovbe"

build_opus_tier "compat" "${HIDDEN_OPUS_FLAGS} ${COMPAT_FLAGS}" "OFF" "OFF"
build_opus_tier "avx2"   "${HIDDEN_OPUS_FLAGS} ${AVX2_FLAGS}" "ON" "ON"

echo "=== All AudioNative dependencies ready under ${BUILD_ROOT} ==="
