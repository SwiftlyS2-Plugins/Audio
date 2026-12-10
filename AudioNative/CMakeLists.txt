cmake_minimum_required(VERSION 3.16)
project(audio_native LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(DEPS_BUILD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/deps" CACHE PATH "Root of built opus/protobuf deps")
set(OPUS_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/opus-1.5.2" CACHE PATH "Path to opus-1.5.2 source")
set(PROTOBUF_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/protobuf-3.21.8/src" CACHE PATH "Path to protobuf-3.21.8/src")
set(PROTOBUF_LITE_LIB "${DEPS_BUILD_ROOT}/protobuf-lite/libprotobuf-lite.a" CACHE FILEPATH "Path to static hidden libprotobuf-lite.a (3.21.8)")
set(OPUS_BUILD_ROOT "${DEPS_BUILD_ROOT}/opus" CACHE PATH "Path to per-tier static libopus.a")
set(EXPORTS_MAP "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
set(DIST_DIR "${CMAKE_CURRENT_BINARY_DIR}/dist")

if(NOT EXISTS "${PROTOBUF_LITE_LIB}")
    message(FATAL_ERROR "Missing static libprotobuf-lite.a at ${PROTOBUF_LITE_LIB}. Run scripts/build_deps.sh first.")
endif()
foreach(tier IN ITEMS compat avx2)
    if(NOT EXISTS "${OPUS_BUILD_ROOT}/${tier}/libopus.a")
        message(FATAL_ERROR "Missing static libopus.a for tier '${tier}' at ${OPUS_BUILD_ROOT}/${tier}/libopus.a. Run scripts/build_deps.sh first.")
    endif()
endforeach()

set(COMPAT_ISA_FLAGS
    -march=x86-64
    -mtune=generic
    -mno-sse3
    -mno-ssse3
    -mno-sse4.1
    -mno-sse4.2
    -mno-avx
    -mno-avx2
    -mno-fma
    -mno-bmi
    -mno-bmi2
    -mno-popcnt
    -mno-lzcnt
    -mno-movbe
    -mno-f16c
)

# ============================================================================
# 1. Universal x86-64-v1 (SSE2-only) Loader: dist/audio_native.so
# ============================================================================
add_library(audio_native_loader MODULE
    src/loader_main.c
)
set_target_properties(audio_native_loader PROPERTIES
    PREFIX ""
    OUTPUT_NAME "audio_native"
    SUFFIX ".so"
    LIBRARY_OUTPUT_DIRECTORY "${DIST_DIR}"
    POSITION_INDEPENDENT_CODE ON
)
target_include_directories(audio_native_loader PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_compile_options(audio_native_loader PRIVATE
    -O2
    -Wall
    -Wextra
    -Werror
    -fvisibility=hidden
    ${COMPAT_ISA_FLAGS}
)
target_link_libraries(audio_native_loader PRIVATE dl)
target_link_options(audio_native_loader PRIVATE
    -Wl,-z,noexecstack
    -Wl,--gc-sections
    -Wl,-Bsymbolic
    -Wl,--exclude-libs,ALL
    "-Wl,--version-script=${EXPORTS_MAP}"
    -Wl,--no-undefined
)

# ============================================================================
# 2. Multi-ISA Backend Builder (compat / avx2; both include runtime AVX-512F/AVX2/SSE2/Scalar ASM mixer)
# ============================================================================
function(add_audio_native_tier TIER_NAME)
    set(ISA_FLAGS ${ARGN})
    set(CORE_TARGET "audio_native_core_${TIER_NAME}")
    set(BACKEND_TARGET "audio_native_${TIER_NAME}")
    set(OPUS_LIB "${OPUS_BUILD_ROOT}/${TIER_NAME}/libopus.a")

    add_library(${CORE_TARGET} STATIC
        src/asm/audio_mixer_x86_64.S
        src/audio_mixer.cpp
        src/engine2_opus.cpp
        src/config_loader.cpp
        src/work_pool.cpp
        src/voice_proto.cpp
        src/telemetry.cpp
        src/audio_engine.cpp
    )
    set_target_properties(${CORE_TARGET} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
    )
    target_include_directories(${CORE_TARGET} PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${PROTOBUF_SRC_DIR}"
        "${OPUS_SRC_DIR}/include"
    )
    target_compile_definitions(${CORE_TARGET} PUBLIC
        _GLIBCXX_USE_CXX11_ABI=0
        AUDIO_HAVE_STATIC_OPUS=1
        "AUDIO_NATIVE_TIER_NAME=\"${TIER_NAME}\""
    )
    target_compile_options(${CORE_TARGET} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-O3 -Wall -Wextra -fno-omit-frame-pointer -ffunction-sections -fdata-sections -fvisibility=hidden -fvisibility-inlines-hidden ${ISA_FLAGS}>
        $<$<COMPILE_LANGUAGE:ASM>:-Wa,--noexecstack>
    )
    target_link_libraries(${CORE_TARGET} PUBLIC
        "${OPUS_LIB}"
        "${PROTOBUF_LITE_LIB}"
        pthread
        dl
        m
    )

    add_library(${BACKEND_TARGET} MODULE
        src/cs2_bridge.cpp
        src/extension_main.cpp
    )
    set_target_properties(${BACKEND_TARGET} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "audio_native_${TIER_NAME}"
        SUFFIX ".so"
        LIBRARY_OUTPUT_DIRECTORY "${DIST_DIR}/backends"
        POSITION_INDEPENDENT_CODE ON
    )
    target_include_directories(${BACKEND_TARGET} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${PROTOBUF_SRC_DIR}"
        "${OPUS_SRC_DIR}/include"
    )
    target_compile_definitions(${BACKEND_TARGET} PRIVATE
        _GLIBCXX_USE_CXX11_ABI=0
        AUDIO_HAVE_STATIC_OPUS=1
        "AUDIO_NATIVE_TIER_NAME=\"${TIER_NAME}\""
    )
    target_compile_options(${BACKEND_TARGET} PRIVATE
        -O3
        -Wall
        -Wextra
        -fno-omit-frame-pointer
        -ffunction-sections
        -fdata-sections
        -fvisibility=hidden
        -fvisibility-inlines-hidden
        ${ISA_FLAGS}
    )
    target_link_libraries(${BACKEND_TARGET} PRIVATE
        ${CORE_TARGET}
        "${OPUS_LIB}"
        "${PROTOBUF_LITE_LIB}"
        pthread
        dl
        m
    )
    target_link_options(${BACKEND_TARGET} PRIVATE
        -Wl,-z,noexecstack
        -Wl,--gc-sections
        -Wl,-Bsymbolic
        -Wl,--exclude-libs,ALL
        "-Wl,--version-script=${EXPORTS_MAP}"
        -Wl,--no-undefined
    )
endfunction()

set(AVX2_ISA_FLAGS
    -march=x86-64
    -msse4.2
    -mpopcnt
    -mavx
    -mavx2
    -mfma
    -mbmi
    -mbmi2
    -mf16c
    -mlzcnt
    -mmovbe
)
add_audio_native_tier(compat ${COMPAT_ISA_FLAGS})
add_audio_native_tier(avx2 ${AVX2_ISA_FLAGS})

add_custom_target(audio_native_dist ALL
    DEPENDS audio_native_loader audio_native_compat audio_native_avx2
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/audio_native.json"
            "${DIST_DIR}/audio_native.json"
)

# ============================================================================
# 3. Standalone Native Unit Tests (100% self-contained)
# ============================================================================
enable_testing()
add_executable(test_audio_native
    tests/test_audio_native.cpp
)
target_include_directories(test_audio_native PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${PROTOBUF_SRC_DIR}"
)
target_compile_definitions(test_audio_native PRIVATE
    _GLIBCXX_USE_CXX11_ABI=0
    "AUDIO_NATIVE_DIST_DIR=\"${DIST_DIR}\""
)
target_compile_options(test_audio_native PRIVATE
    -O3
    -Wall
    -Wextra
    -Wno-unused-parameter
)
target_link_libraries(test_audio_native PRIVATE
    audio_native_core_compat
    "${PROTOBUF_LITE_LIB}"
    pthread
    dl
    m
)

add_test(NAME audio_native_unit_tests COMMAND test_audio_native)
