#requires -Version 5.1
<#
.SYNOPSIS
    Configure and build xxhh_edi (Release) with the portable clang-cl toolchain.

.DESCRIPTION
    Injects the local toolchain (scripts/env.ps1), points CMake at the locally
    extracted Endstone v0.11.13 source and the vendored SQLite3 amalgamation,
    then builds the plugin target. The resulting artifact is
    build/core/endstone_xxhh_edi.dll (endstone_add_plugin adds the prefix).

.PARAMETER Root
    Repository root (defaults to the parent of the scripts folder).

.PARAMETER BuildDir
    CMake binary directory (default: <Root>\build\core).

.PARAMETER Clean
    Delete the build directory before configuring.

.PARAMETER SkipTests
    Configure with -DEDI_BUILD_TESTS=OFF (the plugin itself is always built).

.EXAMPLE
    pwsh -File xxhh-edi/scripts/build-core.ps1
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$BuildDir = '',
    [ValidateSet('Release', 'RelWithDebInfo')]
    [string]$Configuration = 'Release',
    [switch]$Clean,
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'

function Fail([string]$message, [int]$code) {
    Write-Host "[build-core] ERROR: $message" -ForegroundColor Red
    exit $code
}

function Step([string]$message) {
    Write-Host "[build-core] $message" -ForegroundColor Cyan
}

if ([string]::IsNullOrWhiteSpace($Root)) {
    $Root = Split-Path -Parent $PSScriptRoot
}
if (-not (Test-Path -LiteralPath $Root)) {
    Fail "repository root not found: $Root" 2
}
$Root = (Resolve-Path -LiteralPath $Root).Path

$envScript = Join-Path $PSScriptRoot 'env.ps1'
if (-not (Test-Path -LiteralPath $envScript)) {
    Fail "toolchain environment script missing: $envScript" 2
}
Step "injecting portable toolchain from $envScript"
. $envScript -Quiet

$cmakeBinDir = $env:XXHH_CMAKE_BIN
$ninjaBinDir = $env:XXHH_NINJA_BIN
if ([string]::IsNullOrWhiteSpace($cmakeBinDir) -or [string]::IsNullOrWhiteSpace($ninjaBinDir)) {
    Fail 'env.ps1 did not provide XXHH_CMAKE_BIN / XXHH_NINJA_BIN' 2
}
$cmake = Join-Path $cmakeBinDir 'cmake.exe'
$ninja = Join-Path $ninjaBinDir 'ninja.exe'
foreach ($tool in @($cmake, $ninja)) {
    if (-not (Test-Path -LiteralPath $tool)) {
        Fail "required tool not found: $tool" 2
    }
}

$endstoneDir = 'D:\C++\deps\endstone-0.11.13'
$expectedLiteDir = 'D:\C++\deps\expected-lite'
$sqliteDir = Join-Path $Root 'third_party\sqlite3'
if (-not (Test-Path -LiteralPath (Join-Path $endstoneDir 'include\endstone\plugin\plugin.h'))) {
    Fail "Endstone 0.11.13 source missing at $endstoneDir (extract the release tarball there)" 2
}
if (-not (Test-Path -LiteralPath (Join-Path $expectedLiteDir 'include\nonstd\expected.hpp'))) {
    Fail "expected-lite source missing at $expectedLiteDir" 2
}
if (-not (Test-Path -LiteralPath (Join-Path $sqliteDir 'sqlite3.c'))) {
    Fail "SQLite amalgamation missing at $sqliteDir" 2
}

if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $Root 'build\core'
}
if ($Clean -and (Test-Path -LiteralPath $BuildDir)) {
    Step "removing build directory $BuildDir"
    Remove-Item -LiteralPath $BuildDir -Recurse -Force
}
if (-not (Test-Path -LiteralPath $BuildDir)) {
    New-Item -ItemType Directory -Path $BuildDir -Force | Out-Null
}

$testsValue = 'ON'
if ($SkipTests) { $testsValue = 'OFF' }

$cmakeArgs = @(
    '-S', $Root,
    '-B', $BuildDir,
    '-G', 'Ninja',
    "-DCMAKE_BUILD_TYPE=$Configuration",
    '-DCMAKE_C_COMPILER=clang-cl',
    '-DCMAKE_CXX_COMPILER=clang-cl',
    '-DCMAKE_LINKER=lld-link',
    "-DCMAKE_MAKE_PROGRAM=$ninja",
    "-DXXHH_ENDSTONE_SOURCE_DIR=$endstoneDir",
    "-DXXHH_EXPECTED_LITE_SOURCE_DIR=$expectedLiteDir",
    "-DXXHH_SQLITE3_SOURCE_DIR=$sqliteDir",
    "-DEDI_BUILD_TESTS=$testsValue"
)

Step "cmake configure ($Configuration)"
& $cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) {
    Fail "cmake configure failed (exit $LASTEXITCODE)" 1
}

Step "cmake build target xxhh_edi"
& $cmake '--build' $BuildDir '--target' 'xxhh_edi'
if ($LASTEXITCODE -ne 0) {
    Fail "build failed (exit $LASTEXITCODE)" 1
}

$dll = Get-ChildItem -LiteralPath $BuildDir -Recurse -Filter 'endstone_xxhh_edi.dll' -File -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1
if (-not $dll) {
    Fail "build produced no endstone_xxhh_edi.dll under $BuildDir" 1
}

$size = [math]::Round($dll.Length / 1KB, 1)
Step "artifact: $($dll.FullName) ($size KB)"

$dumpbin = $null
if (-not [string]::IsNullOrWhiteSpace($env:XXHH_TOOLS_ROOT)) {
    $dumpbin = Get-ChildItem -Path (Join-Path $env:XXHH_TOOLS_ROOT 'VC\Tools\MSVC') -Recurse `
        -Filter 'dumpbin.exe' -File -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match 'Hostx64\\x64' } |
        Select-Object -First 1 -ExpandProperty FullName
}
if ($dumpbin) {
    $exports = & $dumpbin /nologo /exports $dll.FullName 2>&1
    if ($LASTEXITCODE -ne 0) {
        Write-Host '[build-core] WARNING: dumpbin could not read the DLL exports' -ForegroundColor Yellow
    }
    elseif ($exports -match 'init_endstone_plugin') {
        Step 'verified export: init_endstone_plugin'
    }
    else {
        Fail 'endstone_xxhh_edi.dll does not export init_endstone_plugin' 1
    }
}
else {
    Write-Host '[build-core] WARNING: dumpbin.exe not found; export check skipped' -ForegroundColor Yellow
}

Write-Host ''
Write-Host '[build-core] PASS configured and built Release plugin' -ForegroundColor Green
Write-Host "  dll    : $($dll.FullName)"
Write-Host "  build  : $BuildDir"
exit 0