#requires -Version 5.1
<#
.SYNOPSIS
    Build and run the headless xxhh_edi teleport/home/suicide unit tests.

.DESCRIPTION
    Configures the standalone tests/teleport CMake project with the portable
    clang-cl toolchain, builds edi_teleport_tests and runs it. The binary covers
    coordinate parsing, /tpa requests (dedupe, limits, expiry, deny), safe
    landing across dimensions, /back for death and teleport origins, /spawn
    warmups and cooldowns, home/warp CRUD and menu pages, /suicide confirmation
    and audit, SQLite persistence across a database reopen, and the module
    command/menu registration.

.PARAMETER Root
    Repository root (defaults to the parent of the tests folder).

.PARAMETER BuildDir
    CMake binary directory (default: <Root>\build\teleport).

.PARAMETER Clean
    Delete the build directory before configuring.
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$BuildDir = '',
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'

function Fail([string]$message, [int]$code) {
    Write-Host "[run-teleport] ERROR: $message" -ForegroundColor Red
    exit $code
}

function Step([string]$message) {
    Write-Host "[run-teleport] $message" -ForegroundColor Cyan
}

if ([string]::IsNullOrWhiteSpace($Root)) {
    $Root = Split-Path -Parent $PSScriptRoot
}
if (-not (Test-Path -LiteralPath $Root)) {
    Fail "repository root not found: $Root" 2
}
$Root = (Resolve-Path -LiteralPath $Root).Path

$envScript = Join-Path $Root 'scripts\env.ps1'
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

$testSource = Join-Path $Root 'tests\teleport'
if (-not (Test-Path -LiteralPath $testSource)) {
    Fail "teleport test source missing: $testSource" 2
}
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $Root 'build\teleport'
}
if ($Clean -and (Test-Path -LiteralPath $BuildDir)) {
    Step "removing build directory $BuildDir"
    Remove-Item -LiteralPath $BuildDir -Recurse -Force
}
if (-not (Test-Path -LiteralPath $BuildDir)) {
    New-Item -ItemType Directory -Path $BuildDir -Force | Out-Null
}

$cmakeArgs = @(
    '-S', $testSource,
    '-B', $BuildDir,
    '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    '-DCMAKE_C_COMPILER=clang-cl',
    '-DCMAKE_CXX_COMPILER=clang-cl',
    '-DCMAKE_LINKER=lld-link',
    "-DCMAKE_MAKE_PROGRAM=$ninja"
)

Step 'cmake configure (Release)'
& $cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) {
    Fail "cmake configure failed (exit $LASTEXITCODE)" 1
}

Step 'cmake build target edi_teleport_tests'
& $cmake '--build' $BuildDir '--target' 'edi_teleport_tests'
if ($LASTEXITCODE -ne 0) {
    Fail "test build failed (exit $LASTEXITCODE)" 1
}

$exe = Get-ChildItem -LiteralPath $BuildDir -Recurse -Filter 'edi_teleport_tests.exe' -File -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1
if (-not $exe) {
    Fail "edi_teleport_tests.exe was not produced under $BuildDir" 1
}

Step "running $($exe.FullName)"
& $exe.FullName
$testExit = $LASTEXITCODE
if ($testExit -ne 0) {
    Fail "teleport tests failed (exit $testExit)" 1
}

Write-Host '[run-teleport] PASS teleport, home, warp and suicide unit tests' -ForegroundColor Green
exit 0