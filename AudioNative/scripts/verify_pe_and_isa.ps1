param(
    [string]$DistDir = ""
)

$ErrorActionPreference = "Stop"

if (-not $DistDir) {
    $DistDir = Join-Path (Resolve-Path (Join-Path $PSScriptRoot "..")).Path "build\dist"
}

$Dumpbin = Get-Command dumpbin.exe -ErrorAction SilentlyContinue
if (-not $Dumpbin) {
    $VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $VsWhere) {
        $VsPath = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($VsPath) {
            $Candidate = Get-ChildItem -Path (Join-Path $VsPath "VC\Tools\MSVC") -Filter "dumpbin.exe" -Recurse -ErrorAction SilentlyContinue |
                Where-Object { $_.FullName -match "Hostx64\\x64\\dumpbin\.exe$" } |
                Select-Object -First 1
            if ($Candidate) { $Dumpbin = $Candidate.FullName }
        }
    }
}
if (-not $Dumpbin) {
    throw "dumpbin.exe not found; run from a VS Developer PowerShell or ensure MSVC tools are installed."
}

$Targets = @(
    (Join-Path $DistDir "audio_native.dll"),
    (Join-Path $DistDir "backends\audio_native_compat.dll"),
    (Join-Path $DistDir "backends\audio_native_avx2.dll")
)

Write-Host "=== Windows PE Symbol Isolation & Dependency Gate ==="
foreach ($Dll in $Targets) {
    if (-not (Test-Path $Dll)) {
        throw "FAIL: missing expected DLL: $Dll"
    }
    $Size = (Get-Item $Dll).Length
    Write-Host "-- Auditing $Dll ($Size bytes)"

    # 1. Verify exports: ONLY sw_extension_init
    $ExportsOut = & $Dumpbin /NOLOGO /EXPORTS $Dll | Out-String
    $ExportNames = @()
    foreach ($Line in ($ExportsOut -split "`r?`n")) {
        if ($Line -match "^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+(\S+)") {
            $ExportNames += $Matches[1]
        }
    }
    if ($ExportNames.Count -ne 1 -or $ExportNames[0] -ne "sw_extension_init") {
        throw "FAIL: $Dll exports unexpected symbols: [$($ExportNames -join ', ')] (expected ONLY sw_extension_init)"
    }

    # 2. Verify DLL dependencies: ONLY KERNEL32.dll (static /MT CRT, zero tier0/engine2/vcruntime)
    $DepsOut = & $Dumpbin /NOLOGO /DEPENDENTS $Dll | Out-String
    $Deps = @()
    foreach ($Line in ($DepsOut -split "`r?`n")) {
        if ($Line -match "^\s+([A-Za-z0-9._-]+\.dll)\s*$") {
            $Deps += $Matches[1]
        }
    }
    Write-Host "   Exports:    $($ExportNames -join ', ')"
    Write-Host "   Dependents: $($Deps -join ', ')"

    $Forbidden = $Deps | Where-Object { $_ -notmatch "^(KERNEL32\.dll|api-ms-win-.*)$" }
    if ($Forbidden) {
        throw "FAIL: $Dll has unexpected DLL dependencies: [$($Forbidden -join ', ')]"
    }
}

Write-Host "[PASS] All 3 Windows PE DLLs export ONLY sw_extension_init and depend ONLY on KERNEL32.dll (zero opus/protobuf/tier0/vcruntime leakage)."
