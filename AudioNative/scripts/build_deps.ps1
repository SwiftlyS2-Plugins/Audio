$ErrorActionPreference = "Stop"

$RootDir = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$ThirdParty = Join-Path $RootDir "third_party"
$BuildRoot = Join-Path $RootDir "build\deps"

$OpusVer = "1.5.2"
$OpusSrc = Join-Path $ThirdParty "opus-$OpusVer"
$ProtobufVer = "3.21.8"
$ProtobufSrc = Join-Path $ThirdParty "protobuf-$ProtobufVer"
$S2SdkSrc = Join-Path $ThirdParty "s2sdk"

New-Item -ItemType Directory -Force -Path $ThirdParty, $BuildRoot | Out-Null

# --- 0. Obtain alliedmodders/s2sdk (cs2 branch) headers ---
if (-not (Test-Path (Join-Path $S2SdkSrc "public\networksystem\inetworkmessages.h"))) {
    Write-Host "=== Cloning alliedmodders/s2sdk (cs2) ==="
    if (Test-Path $S2SdkSrc) { Remove-Item -Recurse -Force $S2SdkSrc }
    git clone --depth 1 --branch cs2 https://github.com/alliedmodders/s2sdk.git $S2SdkSrc
    if ($LASTEXITCODE -ne 0) { throw "git clone s2sdk failed" }
}

# --- 1. Obtain opus-1.5.2 source ---
if (-not (Test-Path (Join-Path $OpusSrc "CMakeLists.txt"))) {
    Write-Host "=== Downloading opus-$OpusVer ==="
    $OpusTgz = Join-Path $ThirdParty "opus-$OpusVer.tar.gz"
    Invoke-WebRequest -Uri "https://downloads.xiph.org/releases/opus/opus-$OpusVer.tar.gz" -OutFile $OpusTgz
    tar -xzf $OpusTgz -C $ThirdParty
    if ($LASTEXITCODE -ne 0) { throw "tar extract opus failed" }
    Remove-Item -Force $OpusTgz
}

# --- 2. Obtain protobuf-3.21.8 source ---
if (-not (Test-Path (Join-Path $ProtobufSrc "CMakeLists.txt")) -and -not (Test-Path (Join-Path $ProtobufSrc "cmake\CMakeLists.txt"))) {
    Write-Host "=== Downloading protobuf-cpp-$ProtobufVer ==="
    $PbTgz = Join-Path $ThirdParty "protobuf-$ProtobufVer.tar.gz"
    Invoke-WebRequest -Uri "https://github.com/protocolbuffers/protobuf/releases/download/v21.8/protobuf-cpp-$ProtobufVer.tar.gz" -OutFile $PbTgz
    tar -xzf $PbTgz -C $ThirdParty
    if ($LASTEXITCODE -ne 0) { throw "tar extract protobuf failed" }
    Remove-Item -Force $PbTgz
}

$ProtobufCMakeDir = $ProtobufSrc
if (-not (Test-Path (Join-Path $ProtobufCMakeDir "CMakeLists.txt")) -and (Test-Path (Join-Path $ProtobufSrc "cmake\CMakeLists.txt"))) {
    $ProtobufCMakeDir = Join-Path $ProtobufSrc "cmake"
}

# --- 3. Build static libprotobuf-lite.lib (3.21.8, MSVC x64 Release, /MT) ---
$PbLiteBuild = Join-Path $BuildRoot "protobuf-lite"
$PbLiteLib = Join-Path $PbLiteBuild "Release\libprotobuf-lite.lib"
if (-not (Test-Path $PbLiteLib)) {
    Write-Host "=== Building static libprotobuf-lite.lib $ProtobufVer (MSVC x64 /MT) ==="
    $PbArgs = @(
        "-S", $ProtobufCMakeDir,
        "-B", $PbLiteBuild,
        "-A", "x64",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
        "-Dprotobuf_MSVC_STATIC_RUNTIME=ON",
        "-Dprotobuf_BUILD_TESTS=OFF",
        "-Dprotobuf_BUILD_EXAMPLES=OFF",
        "-Dprotobuf_BUILD_SHARED_LIBS=OFF",
        "-Dprotobuf_BUILD_PROTOC_BINARIES=OFF",
        "-Dprotobuf_WITH_ZLIB=OFF"
    )
    & cmake @PbArgs
    if ($LASTEXITCODE -ne 0) { throw "cmake configure protobuf-lite failed" }

    cmake --build $PbLiteBuild --config Release --target libprotobuf-lite --parallel
    if ($LASTEXITCODE -ne 0) { throw "cmake build libprotobuf-lite failed" }
}

# --- 4. Build per-tier static opus.lib (1.5.2, MSVC x64 Release, /MT) ---
function Build-OpusTier {
    param(
        [string]$Tier,
        [string]$ExtraCFlags,
        [string[]]$ExtraCMakeArgs
    )
    $TierDir = Join-Path $BuildRoot "opus\$Tier"
    $TierLib = Join-Path $TierDir "Release\opus.lib"
    if (Test-Path $TierLib) {
        Write-Host "=== Reusing cached opus.lib for tier '$Tier' ==="
        return
    }
    Write-Host "=== Building static opus.lib $OpusVer for tier '$Tier' (MSVC x64 /MT) ==="
    $CFlags = "/O2 /Gy /Gw"
    if ($ExtraCFlags) { $CFlags = "$CFlags $ExtraCFlags" }

    $ArgsList = @(
        "-S", $OpusSrc,
        "-B", $TierDir,
        "-A", "x64",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
        "-DBUILD_SHARED_LIBS=OFF",
        "-DOPUS_STATIC_RUNTIME=ON",
        "-DOPUS_BUILD_SHARED_LIBRARY=OFF",
        "-DOPUS_BUILD_TESTING=OFF",
        "-DOPUS_BUILD_PROGRAMS=OFF",
        "-DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF",
        "-DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF",
        "-DOPUS_FORTIFY_SOURCE=OFF",
        "-DOPUS_STACK_PROTECTOR=OFF",
        "-DCMAKE_C_FLAGS_RELEASE=$CFlags /DNDEBUG"
    ) + $ExtraCMakeArgs

    & cmake @ArgsList
    if ($LASTEXITCODE -ne 0) { throw "cmake configure opus ($Tier) failed" }

    cmake --build $TierDir --config Release --target opus --parallel
    if ($LASTEXITCODE -ne 0) { throw "cmake build opus ($Tier) failed" }
}

# Tier 1: compat (x86-64-v1 SSE2 baseline with runtime RTCD for SSE4.1/AVX2)
Build-OpusTier -Tier "compat" -ExtraCFlags "" -ExtraCMakeArgs @(
    "-DOPUS_X86_MAY_HAVE_SSE=ON",
    "-DOPUS_X86_MAY_HAVE_SSE2=ON",
    "-DOPUS_X86_MAY_HAVE_SSE4_1=ON",
    "-DOPUS_X86_MAY_HAVE_AVX2=ON",
    "-DOPUS_X86_PRESUME_SSE=ON",
    "-DOPUS_X86_PRESUME_SSE2=ON",
    "-DOPUS_X86_PRESUME_SSE4_1=OFF",
    "-DOPUS_X86_PRESUME_AVX2=OFF"
)

# Tier 2: avx2 (x86-64-v3: /arch:AVX2 + presume AVX2/FMA)
Build-OpusTier -Tier "avx2" -ExtraCFlags "/arch:AVX2" -ExtraCMakeArgs @(
    "-DOPUS_X86_MAY_HAVE_SSE=ON",
    "-DOPUS_X86_MAY_HAVE_SSE2=ON",
    "-DOPUS_X86_MAY_HAVE_SSE4_1=ON",
    "-DOPUS_X86_MAY_HAVE_AVX2=ON",
    "-DOPUS_X86_PRESUME_SSE=ON",
    "-DOPUS_X86_PRESUME_SSE2=ON",
    "-DOPUS_X86_PRESUME_SSE4_1=ON",
    "-DOPUS_X86_PRESUME_AVX2=ON"
)

Write-Host "=== Windows AudioNative dependencies ready under $BuildRoot ==="
Get-Item $PbLiteLib, (Join-Path $BuildRoot "opus\compat\Release\opus.lib"), (Join-Path $BuildRoot "opus\avx2\Release\opus.lib") | Format-Table FullName, Length
