#requires -Version 5.1
<#
.SYNOPSIS
    Build and run the headless xxhh_edi menu-module unit tests.

.DESCRIPTION
    Injects the portable clang-cl toolchain (scripts/env.ps1), configures the
    standalone tests/menu CMake project (which reuses the portable core units,
    no SQLite and no Endstone SDK) and runs edi_menu_tests.exe.

.PARAMETER Root
    Repository root (defaults to the parent of the tests folder).

.PARAMETER BuildDir
    CMake binary directory (default: <Root>\build\menu).

.EXAMPLE
    pwsh -File xxhh-edi/tests/run-menu.ps1
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$BuildDir = ''
)

$ErrorActionPreference = 'Stop'

function Fail([string]$message, [int]$code) {
    Write-Host "[run-menu] ERROR: $message" -ForegroundColor Red
    exit $code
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

if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $Root 'build\menu'
}
if (-not (Test-Path -LiteralPath $BuildDir)) {
    New-Item -ItemType Directory -Path $BuildDir -Force | Out-Null
}

$testSource = Join-Path $Root 'tests\menu'
if (-not (Test-Path -LiteralPath (Join-Path $testSource 'CMakeLists.txt'))) {
    Fail "menu test project missing: $testSource\CMakeLists.txt" 2
}

$cmakeArgs = @(
    '-S', $testSource,
    '-B', $BuildDir,
    '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    '-DCMAKE_CXX_COMPILER=clang-cl',
    '-DCMAKE_LINKER=lld-link',
    "-DCMAKE_MAKE_PROGRAM=$ninja"
)
& $cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) {
    Fail "cmake configure failed (exit $LASTEXITCODE)" 1
}

& $cmake '--build' $BuildDir '--target' 'edi_menu_tests'
if ($LASTEXITCODE -ne 0) {
    Fail "test build failed (exit $LASTEXITCODE)" 1
}

$exe = Get-ChildItem -LiteralPath $BuildDir -Recurse -Filter 'edi_menu_tests.exe' -File |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1
if (-not $exe) {
    Fail "edi_menu_tests.exe was not produced under $BuildDir" 1
}

Write-Host "[run-menu] running $($exe.FullName)" -ForegroundColor Cyan
& $exe.FullName
$testExit = $LASTEXITCODE
if ($testExit -ne 0) {
    Fail "menu tests failed (exit $testExit)" 1
}

Write-Host '[run-menu] PASS menu unit tests' -ForegroundColor Green
exit 0