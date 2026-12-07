#requires -Version 5.1
<#
.SYNOPSIS
    Build and run the headless xxhh_edi core unit tests.

.DESCRIPTION
    Configures the project with -DEDI_BUILD_TESTS=ON (reusing the toolchain
    environment), builds the edi_core_tests executable and runs it. The test
    binary covers the SQLite repositories, TOML configuration, i18n, command
    dispatch and the Endstone command/permission registration metadata.

.PARAMETER Root
    Repository root (defaults to the parent of the tests folder).

.PARAMETER BuildDir
    CMake binary directory (default: <Root>\build\core).
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$BuildDir = ''
)

$ErrorActionPreference = 'Stop'

function Fail([string]$message, [int]$code) {
    Write-Host "[run-core] ERROR: $message" -ForegroundColor Red
    exit $code
}

if ([string]::IsNullOrWhiteSpace($Root)) {
    $Root = Split-Path -Parent $PSScriptRoot
}
if (-not (Test-Path -LiteralPath $Root)) {
    Fail "repository root not found: $Root" 2
}
$Root = (Resolve-Path -LiteralPath $Root).Path

$scriptsDir = Join-Path $Root 'scripts'
$envScript = Join-Path $scriptsDir 'env.ps1'
if (-not (Test-Path -LiteralPath $envScript)) {
    Fail "toolchain environment script missing: $envScript" 2
}
. $envScript -Quiet

$cmake = Join-Path $env:XXHH_CMAKE_BIN 'cmake.exe'
$ninja = Join-Path $env:XXHH_NINJA_BIN 'ninja.exe'
foreach ($tool in @($cmake, $ninja)) {
    if (-not (Test-Path -LiteralPath $tool)) {
        Fail "required tool not found: $tool" 2
    }
}

$endstoneDir = 'D:\C++\deps\endstone-0.11.13'
$expectedLiteDir = 'D:\C++\deps\expected-lite'
if (-not (Test-Path -LiteralPath (Join-Path $endstoneDir 'include\endstone\plugin\plugin.h'))) {
    Fail "Endstone source missing at $endstoneDir" 2
}
if (-not (Test-Path -LiteralPath (Join-Path $expectedLiteDir 'include\nonstd\expected.hpp'))) {
    Fail "expected-lite source missing at $expectedLiteDir" 2
}

if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $Root 'build\core'
}
if (-not (Test-Path -LiteralPath $BuildDir)) {
    New-Item -ItemType Directory -Path $BuildDir -Force | Out-Null
}

$cmakeArgs = @(
    '-S', $Root,
    '-B', $BuildDir,
    '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    '-DCMAKE_C_COMPILER=clang-cl',
    '-DCMAKE_CXX_COMPILER=clang-cl',
    '-DCMAKE_LINKER=lld-link',
    "-DCMAKE_MAKE_PROGRAM=$ninja",
    "-DXXHH_ENDSTONE_SOURCE_DIR=$endstoneDir",
    "-DXXHH_EXPECTED_LITE_SOURCE_DIR=$expectedLiteDir",
    "-DXXHH_SQLITE3_SOURCE_DIR=$(Join-Path $Root 'third_party\sqlite3')",
    '-DEDI_BUILD_TESTS=ON'
)
& $cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) {
    Fail "cmake configure failed (exit $LASTEXITCODE)" 1
}

& $cmake '--build' $BuildDir '--target' 'edi_core_tests'
if ($LASTEXITCODE -ne 0) {
    Fail "test build failed (exit $LASTEXITCODE)" 1
}

$exe = Get-ChildItem -LiteralPath $BuildDir -Recurse -Filter 'edi_core_tests.exe' -File |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1
if (-not $exe) {
    Fail "edi_core_tests.exe was not produced under $BuildDir" 1
}

Write-Host "[run-core] running $($exe.FullName)" -ForegroundColor Cyan
& $exe.FullName
$testExit = $LASTEXITCODE
if ($testExit -ne 0) {
    Fail "core tests failed (exit $testExit)" 1
}

Write-Host '[run-core] PASS core unit tests' -ForegroundColor Green
exit 0