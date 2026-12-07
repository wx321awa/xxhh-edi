#requires -Version 5.1
<#
.SYNOPSIS
    xxhh_edi 便携工具链环境注入（只改当前进程环境，不改系统 PATH / 注册表）。

.DESCRIPTION
    工具链来自 Visual Studio Build Tools 17.14 的离线布局（layout），由
    scripts/build-env.ps1 解包到 D:\C++\vs，包含：
      * MSVC v143 工具集（cl.exe / link.exe / lib.exe，工具集目录 14.44.35207）
      * Windows SDK 10.0.26100.0（um / shared / ucrt / winrt 头文件与 x64 库）
      * LLVM/clang-cl + lld-link（Endstone 在 WIN32 下强制 Clang + MSVC 前端）
      * CMake 3.31.x 与 Ninja（便携目录，不写系统 PATH）

    用法（点源，环境变量留在当前会话）：
        . .\scripts\env.ps1
        clang-cl --version
        cmake -G Ninja ...

    可选参数：
        -Quiet    不打印摘要
        -Force    忽略已存在的 D:\C++\msvc\toolchain.json，重新探测

.NOTES
    本脚本不会调用 vcvarsall.bat，也不依赖已安装的 Visual Studio。
#>
param(
    [switch]$Quiet,
    [switch]$Force
)

$ErrorActionPreference = 'Stop'

$ToolsRoot    = 'D:\C++\vs'
$ManifestPath = 'D:\C++\msvc\toolchain.json'

# ---------------------------------------------------------------- helpers ----
function Join-PathSafe {
    param([string]$Base, [string]$Child)
    if ([string]::IsNullOrWhiteSpace($Base)) { return $null }
    $p = Join-Path $Base $Child
    if (Test-Path -LiteralPath $p) { return $p }
    return $null
}

function Get-VersionedSubdir {
    param([string]$Root)
    if (-not (Test-Path -LiteralPath $Root)) { return $null }
    Get-ChildItem -LiteralPath $Root -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d+(\.\d+){1,3}$' } |
        Sort-Object { try { [version]$_.Name } catch { [version]'0.0.0' } } -Descending |
        Select-Object -First 1 -ExpandProperty FullName
}

function Add-PathEntry {
    param($List, [string]$Dir)
    if ([string]::IsNullOrWhiteSpace($Dir)) { return }
    if (-not (Test-Path -LiteralPath $Dir)) { return }
    $full = (Resolve-Path -LiteralPath $Dir).Path.TrimEnd('\')
    $exists = $false
    foreach ($x in $List) { if ($x -ieq $full) { $exists = $true; break } }
    if (-not $exists) { [void]$List.Add($full) }
}

# ---------------------------------------------------------------- discover ---
$manifest = $null
if ((Test-Path -LiteralPath $ManifestPath) -and -not $Force) {
    try { $manifest = Get-Content -LiteralPath $ManifestPath -Raw | ConvertFrom-Json } catch { $manifest = $null }
}

$msvcVersion = $null
if ($manifest -and $manifest.msvc -and $manifest.msvc.version) { $msvcVersion = $manifest.msvc.version }
if (-not $msvcVersion) {
    $d = Get-VersionedSubdir (Join-Path $ToolsRoot 'VC\Tools\MSVC')
    if ($d) { $msvcVersion = Split-Path $d -Leaf }
}

$sdkVersion = $null
if ($manifest -and $manifest.sdk -and $manifest.sdk.version) { $sdkVersion = $manifest.sdk.version }
if (-not $sdkVersion) {
    $d = Get-VersionedSubdir (Join-Path $ToolsRoot 'Windows Kits\10\Include')
    if ($d) { $sdkVersion = Split-Path $d -Leaf }
}

if (-not $msvcVersion) { throw "未找到 MSVC 工具集：$ToolsRoot\VC\Tools\MSVC。请先运行 scripts/build-env.ps1。" }
if (-not $sdkVersion)  { throw "未找到 Windows SDK：$ToolsRoot\Windows Kits\10\Include。请先运行 scripts/build-env.ps1。" }

$MsvcDir  = Join-Path $ToolsRoot "VC\Tools\MSVC\$msvcVersion"
$SdkDir   = Join-Path $ToolsRoot 'Windows Kits\10'
$SdkInc   = Join-Path $SdkDir "Include\$sdkVersion"
$SdkLib   = Join-Path $SdkDir "Lib\$sdkVersion"
$SdkBin   = Join-Path $SdkDir "bin\$sdkVersion\x64"

$clangBin = $null
foreach ($cand in @(
    (Join-Path $ToolsRoot 'VC\Tools\Llvm\x64\bin'),
    (Join-Path $ToolsRoot 'VC\Tools\Llvm\bin')
)) {
    if (Test-Path -LiteralPath (Join-Path $cand 'clang-cl.exe')) { $clangBin = $cand; break }
}

$CMakeBin = Join-Path $ToolsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
$NinjaBin = Join-Path $ToolsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'

if (-not $clangBin) {
    Write-Warning "未找到 clang-cl.exe（$ToolsRoot\VC\Tools\Llvm\x64\bin）。LLVM 组件尚未解包，scripts/build-env.ps1 会引导下载/解包。"
}

# ------------------------------------------------------------------- PATH ----
$pathList = New-Object System.Collections.Generic.List[string]
foreach ($dir in @(
    (Join-Path $MsvcDir 'bin\Hostx64\x64'),
    $clangBin,
    $CMakeBin,
    $NinjaBin,
    $SdkBin
)) { Add-PathEntry $pathList $dir }

# 已有 PATH 条目原样保留（去重后追加在后面）
foreach ($entry in ($env:PATH -split ';')) {
    if ([string]::IsNullOrWhiteSpace($entry)) { continue }
    $trimmed = $entry.Trim().TrimEnd('\')
    $dup = $false
    foreach ($x in $pathList) { if ($x -ieq $trimmed) { $dup = $true; break } }
    if (-not $dup) { [void]$pathList.Add($entry.Trim()) }
}
$env:PATH = ($pathList -join ';')

# ------------------------------------------------------- INCLUDE / LIB ------
$includeDirs = @()
foreach ($d in @(
    (Join-Path $MsvcDir 'include'),
    (Join-Path $SdkInc 'ucrt'),
    (Join-Path $SdkInc 'shared'),
    (Join-Path $SdkInc 'um'),
    (Join-Path $SdkInc 'winrt'),
    (Join-Path $MsvcDir 'include\msclr')
)) { if (Test-Path -LiteralPath $d) { $includeDirs += $d } }

$libDirs = @()
foreach ($d in @(
    (Join-Path $MsvcDir 'lib\x64'),
    (Join-Path $SdkLib 'ucrt\x64'),
    (Join-Path $SdkLib 'um\x64')
)) { if (Test-Path -LiteralPath $d) { $libDirs += $d } }

$env:INCLUDE = ($includeDirs -join ';')
$env:LIB     = ($libDirs -join ';')

# --------------------------------------------------- MSVC / SDK 变量 --------
$env:VCINSTALLDIR            = (Join-Path $ToolsRoot 'VC') + '\'
$env:VCToolsInstallDir       = $MsvcDir.TrimEnd('\') + '\'
$env:VCToolsVersion          = $msvcVersion
$env:WindowsSdkDir           = $SdkDir.TrimEnd('\') + '\'
$env:WindowsSDKVersion       = $sdkVersion.TrimEnd('\') + '\'
$env:UCRTVersion             = $sdkVersion.TrimEnd('\') + '\'
$env:UniversalCRTSdkDir      = $SdkDir.TrimEnd('\') + '\'
$env:WindowsSdkVerBinPath    = $SdkBin.TrimEnd('\') + '\'
$env:WindowsSdkBinPath       = (Join-Path $SdkDir "bin\$sdkVersion") + '\'

# ------------------------------------------------------------- CMake 变量 ---
$env:CMAKE_GENERATOR             = 'Ninja'
$env:CMAKE_BUILD_TYPE            = 'Release'
$env:CMAKE_C_COMPILER            = 'clang-cl.exe'
$env:CMAKE_CXX_COMPILER          = 'clang-cl.exe'
$env:CMAKE_C_COMPILER_FRONTEND_VARIANT = 'MSVC'
$env:CMAKE_CXX_COMPILER_FRONTEND_VARIANT = 'MSVC'
$env:CMAKE_C_COMPILER_ID         = 'Clang'
$env:CMAKE_LINKER                = 'lld-link.exe'
$env:CMAKE_MT                    = 'mt.exe'
$env:CMAKE_RC_COMPILER           = 'rc.exe'
$env:CMAKE_EXPORT_COMPILE_COMMANDS = 'ON'

# 供 build.ps1 / deploy.ps1 使用的自定义变量
$env:XXHH_TOOLS_ROOT    = $ToolsRoot
$env:XXHH_TOOLCHAIN     = 'portable-vsbuildtools-clangcl'
$env:XXHH_MSVC_VERSION  = $msvcVersion
$env:XXHH_SDK_VERSION   = $sdkVersion
$env:XXHH_CLANG_BIN     = $clangBin
$env:XXHH_CMAKE_BIN     = $CMakeBin
$env:XXHH_NINJA_BIN     = $NinjaBin

if (-not $Quiet) {
    $cmakeExe = Join-Path $CMakeBin 'cmake.exe'
    $ninjaExe = Join-Path $NinjaBin 'ninja.exe'
    Write-Host ''
    Write-Host 'xxhh_edi 便携工具链环境已注入（仅当前进程，系统 PATH 未改动）' -ForegroundColor Cyan
    Write-Host ("  clang-cl : {0}" -f $(if ($clangBin) { Join-Path $clangBin 'clang-cl.exe' } else { '缺失' }))
    Write-Host ("  lld-link : {0}" -f $(if ($clangBin) { Join-Path $clangBin 'lld-link.exe' } else { '缺失' }))
    Write-Host ("  cl.exe   : {0}" -f (Join-Path $MsvcDir 'bin\Hostx64\x64\cl.exe'))
    Write-Host ("  cmake    : {0}" -f $cmakeExe)
    Write-Host ("  ninja    : {0}" -f $ninjaExe)
    Write-Host ("  MSVC     : {0}" -f $msvcVersion)
    Write-Host ("  SDK      : {0}  (INCLUDE/LIB 已按 x64 配置)" -f $sdkVersion)
    Write-Host '  PATH 追加 : MSVC bin, LLVM bin, CMake bin, Ninja, SDK bin'
    Write-Host '提示：用点源方式加载（. .\scripts\env.ps1）' -ForegroundColor DarkGray
    Write-Host ''
}