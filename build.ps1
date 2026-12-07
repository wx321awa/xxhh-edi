#requires -Version 5.1
<#
.SYNOPSIS
    One-command Release build of the xxhh_edi plugin.

.DESCRIPTION
    Reuses scripts/build-core.ps1 (portable clang-cl/lld-link/Ninja toolchain and
    the local Endstone 0.11.13 / expected-lite / SQLite sources) and leaves the
    artifact at build/Release/endstone_xxhh_edi.dll.

.PARAMETER Clean
    Delete the build directory before configuring.

.PARAMETER SkipTests
    Configure with -DEDI_BUILD_TESTS=OFF (tests are not built by this target
    either way).

.EXAMPLE
    pwsh -File xxhh-edi/build.ps1
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$BuildDir = '',
    [switch]$Clean,
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'

function Fail([string]$message, [int]$code) {
    Write-Host "[build] ERROR: $message" -ForegroundColor Red
    exit $code
}

if ([string]::IsNullOrWhiteSpace($Root)) {
    $Root = $PSScriptRoot
}
if (-not (Test-Path -LiteralPath $Root)) {
    Fail "repository root not found: $Root" 2
}
$Root = (Resolve-Path -LiteralPath $Root).Path

$coreBuilder = Join-Path $Root 'scripts\build-core.ps1'
if (-not (Test-Path -LiteralPath $coreBuilder)) {
    Fail "core build script missing: $coreBuilder" 2
}
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $Root 'build\Release'
}

$powershell = Join-Path $PSHOME 'powershell.exe'
$coreArgs = @(
    '-NoProfile',
    '-ExecutionPolicy', 'Bypass',
    '-File', $coreBuilder,
    '-Root', $Root,
    '-BuildDir', $BuildDir
)
if ($Clean) { $coreArgs += '-Clean' }
if ($SkipTests) { $coreArgs += '-SkipTests' }

Write-Host "[build] configuring and building Release into $BuildDir" -ForegroundColor Cyan
& $powershell @coreArgs
if ($LASTEXITCODE -ne 0) {
    Fail "core build failed (exit $LASTEXITCODE)" 1
}

$dll = Join-Path $BuildDir 'endstone_xxhh_edi.dll'
if (-not (Test-Path -LiteralPath $dll)) {
    Fail "build did not produce $dll" 1
}
$item = Get-Item -LiteralPath $dll
$hash = (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash
Write-Host ''
Write-Host '[build] PASS Release plugin built' -ForegroundColor Green
Write-Host "  dll    : $($item.FullName)"
Write-Host ("  size   : {0:N0} bytes" -f $item.Length)
Write-Host "  sha256 : $hash"
exit 0