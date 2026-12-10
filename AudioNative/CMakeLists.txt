cmake_minimum_required(VERSION 3.16)
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(WIN32)
    project(audio_native LANGUAGES C CXX)
else()
    project(audio_native LANGUAGES C CXX ASM)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(DEPS_BUILD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/deps" CACHE PATH "Root of built opus/protobuf deps")
set(S2SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/s2sdk" CACHE PATH "Path to alliedmodders/s2sdk (cs2 branch)")
set(OPUS_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/opus-1.5.2" CACHE PATH "Path to opus-1.5.2 source")
set(PROTOBUF_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/protobuf-3.21.8/src" CACHE PATH "Path to protobuf-3.21.8/src")
set(OPUS_BUILD_ROOT "${DEPS_BUILD_ROOT}/opus" CACHE PATH "Path to per-tier static libopus")
set(EXPORTS_MAP "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
set(DIST_DIR "${CMAKE_CURRENT_BINARY_DIR}/dist")

if(WIN32)
    set(_DEFAULT_PB_LIB "${DEPS_BUILD_ROOT}/protobuf-lite/Release/libprotobuf-lite.lib")
    if(NOT EXISTS "${_DEFAULT_PB_LIB}")
        set(_DEFAULT_PB_LIB "${DEPS_BUILD_ROOT}/protobuf-lite/libprotobuf-lite.lib")
    endif()
    set(PROTOBUF_LITE_LIB "${_DEFAULT_PB_LIB}" CACHE FILEPATH "Path to static libprotobuf-lite.lib (3.21.8)")
else()
    set(PROTOBUF_LITE_LIB "${DEPS_BUILD_ROOT}/protobuf-lite/libprotobuf-lite.a" CACHE FILEPATH "Path to static hidden libprotobuf-lite.a (3.21.8)")
endif()

if(NOT EXISTS "${S2SDK_DIR}/public/networksystem/inetworkmessages.h")
    message(FATAL_ERROR "Missing alliedmodders/s2sdk at ${S2SDK_DIR}. Run scripts/build_deps.{sh,ps1} first.")
endif()

if(NOT EXISTS "${PROTOBUF_LITE_LIB}")
    message(FATAL_ERROR "Missing static libprotobuf-lite at ${PROTOBUF_LITE_LIB}. Run scripts/build_deps.{sh,ps1} first.")
endif()

foreach(tier IN ITEMS compat avx2)
    if(WIN32)
        set(_OPUS_CANDIDATE "${OPUS_BUILD_ROOT}/${tier}/Release/opus.lib")
        if(NOT EXISTS "${_OPUS_CANDIDATE}")
            set(_OPUS_CANDIDATE "${OPUS_BUILD_ROOT}/${tier}/opus.lib")
        endif()
    else()
        set(_OPUS_CANDIDATE "${OPUS_BUILD_ROOT}/${tier}/libopus.a")
    endif()
    if(NOT EXISTS "${_OPUS_CANDIDATE}")
        message(FATAL_ERROR "Missing static libopus for tier '${tier}' at ${_OPUS_CANDIDATE}. Run scripts/build_deps.{sh,ps1} first.")
    endif()
    set(OPUS_LIB_${tier} "${_OPUS_CANDIDATE}")
endforeach()

if(NOT MSVC)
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
else()
    # MSVC x64 defaults to pure x86-64-v1 (SSE2-only) when no /arch: flag is passed.
    set(COMPAT_ISA_FLAGS "")
    set(AVX2_ISA_FLAGS "/arch:AVX2")
endif()

# Helper to pin output directory cleanly for both single-config and multi-config generators
function(set_dist_output_dir TARGET DIR)
    set_target_properties(${TARGET} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${DIR}"
        LIBRARY_OUTPUT_DIRECTORY "${DIR}"
    )
    foreach(cfg IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set_target_properties(${TARGET} PROPERTIES
            "RUNTIME_OUTPUT_DIRECTORY_${cfg}" "${DIR}"
            "LIBRARY_OUTPUT_DIRECTORY_${cfg}" "${DIR}"
        )
    endforeach()
endfunction()

# ============================================================================
# 1. Universal x86-64-v1 (SSE2-only) Loader: dist/audio_native.{so,dll}
# ============================================================================
add_library(audio_native_loader MODULE
    src/loader_main.c
)
set_target_properties(audio_native_loader PROPERTIES
    PREFIX ""
    OUTPUT_NAME "audio_native"
    POSITION_INDEPENDENT_CODE ON
)
if(WIN32)
    set_target_properties(audio_native_loader PROPERTIES SUFFIX ".dll")
else()
    set_target_properties(audio_native_loader PROPERTIES SUFFIX ".so")
endif()
set_dist_output_dir(audio_native_loader "${DIST_DIR}")

target_include_directories(audio_native_loader PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
if(MSVC)
    target_compile_definitions(audio_native_loader PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
    target_compile_options(audio_native_loader PRIVATE
        /O2
        /W3
        /WX
        /Gy
        /Gw
        /utf-8
    )
    target_link_options(audio_native_loader PRIVATE
        /OPT:REF
        /OPT:ICF
    )
else()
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
endif()

# ============================================================================
# 2. Multi-ISA Backend Builder (compat / avx2; both include runtime AVX-512F/AVX2/SSE2/Scalar SIMD mixer)
# ============================================================================
function(add_audio_native_tier TIER_NAME)
    set(ISA_FLAGS ${ARGN})
    set(CORE_TARGET "audio_native_core_${TIER_NAME}")
    set(BACKEND_TARGET "audio_native_${TIER_NAME}")
    set(OPUS_LIB "${OPUS_LIB_${TIER_NAME}}")

    if(WIN32)
        set(MIXER_SIMD_SOURCES
            src/simd/audio_mixer_sse2.cpp
            src/simd/audio_mixer_avx2.cpp
            src/simd/audio_mixer_avx512.cpp
        )
    else()
        set(MIXER_SIMD_SOURCES
            src/asm/audio_mixer_x86_64.S
        )
    endif()

    add_library(${CORE_TARGET} STATIC
        ${MIXER_SIMD_SOURCES}
        src/audio_mixer.cpp
        src/work_pool.cpp
        src/voice_proto.cpp
        src/audio_engine.cpp
    )
    set_target_properties(${CORE_TARGET} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
    )
    target_include_directories(${CORE_TARGET} PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_include_directories(${CORE_TARGET} SYSTEM PUBLIC
        "${PROTOBUF_SRC_DIR}"
        "${OPUS_SRC_DIR}/include"
    )
    target_compile_definitions(${CORE_TARGET} PUBLIC
        AUDIO_HAVE_STATIC_OPUS=1
        "AUDIO_NATIVE_TIER_NAME=\"${TIER_NAME}\""
    )

    if(MSVC)
        target_compile_definitions(${CORE_TARGET} PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            _CRT_SECURE_NO_WARNINGS
        )
        target_compile_options(${CORE_TARGET} PRIVATE
            /O2
            /W3
            /EHsc
            /Gy
            /Gw
            /utf-8
            /Zc:__cplusplus
            ${ISA_FLAGS}
        )
        # Per-file ISA flags for runtime-dispatched Windows SIMD mixer kernels.
        # Note: in compat tier, only the CPUID/XCR0-guarded files get /arch:AVX2 or /arch:AVX512.
        set_source_files_properties(src/simd/audio_mixer_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        set_source_files_properties(src/simd/audio_mixer_avx512.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
        target_link_libraries(${CORE_TARGET} PUBLIC
            "${OPUS_LIB}"
            "${PROTOBUF_LITE_LIB}"
        )
    else()
        target_compile_definitions(${CORE_TARGET} PUBLIC
            _GLIBCXX_USE_CXX11_ABI=0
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
    endif()

    add_library(${BACKEND_TARGET} MODULE
        src/cs2_bridge.cpp
        src/extension_main.cpp
    )
    set_target_properties(${BACKEND_TARGET} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "audio_native_${TIER_NAME}"
        POSITION_INDEPENDENT_CODE ON
    )
    if(WIN32)
        set_target_properties(${BACKEND_TARGET} PROPERTIES SUFFIX ".dll")
    else()
        set_target_properties(${BACKEND_TARGET} PROPERTIES SUFFIX ".so")
    endif()
    set_dist_output_dir(${BACKEND_TARGET} "${DIST_DIR}/backends")

    target_include_directories(${BACKEND_TARGET} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_include_directories(${BACKEND_TARGET} SYSTEM PRIVATE
        "${S2SDK_DIR}/public"
        "${S2SDK_DIR}/public/tier0"
        "${S2SDK_DIR}/public/tier1"
        "${S2SDK_DIR}/public/engine"
        "${S2SDK_DIR}/public/engine2"
        "${S2SDK_DIR}/public/mathlib"
        "${S2SDK_DIR}/common"
        "${S2SDK_DIR}/game/shared"
        "${S2SDK_DIR}/game/server"
        "${PROTOBUF_SRC_DIR}"
        "${OPUS_SRC_DIR}/include"
    )

    if(MSVC)
        target_compile_definitions(${BACKEND_TARGET} PRIVATE
            WIN32
            _WIN32
            WIN64
            _WIN64
            _WINDOWS
            PLATFORM_WINDOWS
            PLATFORM_WINDOWS_PC
            PLATFORM_64BITS
            X64BITS
            COMPILER_MSVC
            COMPILER_MSVC64
            NOMINMAX
            _CRT_SECURE_NO_WARNINGS
            AUDIO_HAVE_STATIC_OPUS=1
            "AUDIO_NATIVE_TIER_NAME=\"${TIER_NAME}\""
        )
        target_compile_options(${BACKEND_TARGET} PRIVATE
            /O2
            /W3
            /EHsc
            /Gy
            /Gw
            /utf-8
            /Zc:__cplusplus
            /wd4100
            /wd4201
            /wd4244
            /wd4267
            /wd4324
            ${ISA_FLAGS}
        )
        target_link_libraries(${BACKEND_TARGET} PRIVATE
            ${CORE_TARGET}
            "${OPUS_LIB}"
            "${PROTOBUF_LITE_LIB}"
        )
        target_link_options(${BACKEND_TARGET} PRIVATE
            /OPT:REF
            /OPT:ICF
        )
    else()
        target_compile_definitions(${BACKEND_TARGET} PRIVATE
            _LINUX
            LINUX
            POSIX
            GNUC
            COMPILER_GCC
            X64BITS
            PLATFORM_64BITS
            _GLIBCXX_USE_CXX11_ABI=0
            AUDIO_HAVE_STATIC_OPUS=1
            "AUDIO_NATIVE_TIER_NAME=\"${TIER_NAME}\""
            _finite=finite
            stricmp=strcasecmp
            _stricmp=strcasecmp
            strnicmp=strncasecmp
            _strnicmp=strncasecmp
            strcmpi=strcasecmp
            _vsnprintf=vsnprintf
            _alloca=alloca
        )
        target_compile_options(${BACKEND_TARGET} PRIVATE
            -O3
            -Wall
            -Wextra
            -Wno-invalid-offsetof
            -Wno-overloaded-virtual
            -Wno-non-virtual-dtor
            -Wno-unused-parameter
            -Wno-sign-compare
            -Wno-register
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
            -static-libstdc++
            -static-libgcc
            -Wl,-z,noexecstack
            -Wl,--gc-sections
            -Wl,-Bsymbolic
            -Wl,--exclude-libs,ALL
            "-Wl,--version-script=${EXPORTS_MAP}"
            -Wl,--no-undefined
        )
    endif()
endfunction()

add_audio_native_tier(compat ${COMPAT_ISA_FLAGS})
add_audio_native_tier(avx2 ${AVX2_ISA_FLAGS})

add_custom_target(audio_native_dist ALL
    DEPENDS audio_native_loader audio_native_compat audio_native_avx2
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
)
target_include_directories(test_audio_native SYSTEM PRIVATE
    "${PROTOBUF_SRC_DIR}"
)
target_compile_definitions(test_audio_native PRIVATE
    "AUDIO_NATIVE_DIST_DIR=\"${DIST_DIR}\""
)
if(MSVC)
    target_compile_definitions(test_audio_native PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
    target_compile_options(test_audio_native PRIVATE
        /O2
        /W3
        /EHsc
        /utf-8
        /Zc:__cplusplus
        /wd4100
    )
    target_link_libraries(test_audio_native PRIVATE
        audio_native_core_compat
        "${PROTOBUF_LITE_LIB}"
    )
else()
    target_compile_definitions(test_audio_native PRIVATE
        _GLIBCXX_USE_CXX11_ABI=0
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
endif()

add_test(NAME audio_native_unit_tests COMMAND test_audio_native)
