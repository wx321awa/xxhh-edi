#requires -Version 5.1
<#
.SYNOPSIS
    xxhh_edi 便携工具链自检 / 引导脚本。

.DESCRIPTION
    1) 若 D:\C++\vs 中缺少 clang-cl.exe 且 D:\C++\downloads\llvm-clang-payload.vsix 存在，
       自动解包 LLVM 载荷到 D:\C++\vs（-CheckOnly 时跳过解包）。
    2) 注入便携工具链环境（scripts/env.ps1）。
    3) 依次校验：cl.exe 版本、clang-cl 版本、lld-link 版本、CMake >= 3.29、Ninja、
       Windows SDK 头/工具、clang-cl 直接编译 Release hello.dll、
       CMake + Ninja + clang-cl + lld-link 端到端 Release 构建。
    4) 生成清单 D:\C++\msvc\toolchain.json 供 build.ps1 / deploy.ps1 使用。

    全部通过时退出码 0，任一失败退出码 1。

.PARAMETER CheckOnly
    只做检查（不下载、不解包）。验收命令：
        pwsh -File xxhh-edi/scripts/build-env.ps1 -CheckOnly

.PARAMETER Quiet
    只输出最终结果，不打印逐项过程。
#>
param(
    [switch]$CheckOnly,
    [switch]$Quiet
)

$ErrorActionPreference = 'Stop'
$ToolsRoot   = 'D:\C++\vs'
$DownloadDir = 'D:\C++\downloads'
$ClangVsix   = Join-Path $DownloadDir 'llvm-clang-payload.vsix'
$WorkRoot    = 'D:\C++\build\toolchain-selftest'
$ToolchainManifest = 'D:\C++\msvc\toolchain.json'

$script:Results = New-Object System.Collections.ArrayList

# ---------------------------------------------------------------- helpers ----
function Quote-Arg {
    param([string]$Arg)
    if ([string]::IsNullOrEmpty($Arg)) { return '""' }
    if ($Arg -match '[\s"]') {
        return '"' + ($Arg -replace '"', '\"') + '"'
    }
    return $Arg
}

function Invoke-Capture {
    param([string]$Exe, [string[]]$Arguments = @())
    $outFile = [System.IO.Path]::GetTempFileName()
    $errFile = [System.IO.Path]::GetTempFileName()
    $argStr = ''
    if ($Arguments.Count -gt 0) {
        $argStr = (($Arguments | ForEach-Object { Quote-Arg $_ }) -join ' ')
    }
    $sp = @{
        FilePath               = $Exe
        NoNewWindow            = $true
        Wait                   = $true
        PassThru               = $true
        RedirectStandardOutput = $outFile
        RedirectStandardError  = $errFile
    }
    if ($argStr) { $sp['ArgumentList'] = $argStr }
    $p = Start-Process @sp
    $out = ''
    $err = ''
    if (Test-Path -LiteralPath $outFile) { $out = [string](Get-Content -LiteralPath $outFile -Raw) }
    if (Test-Path -LiteralPath $errFile) { $err = [string](Get-Content -LiteralPath $errFile -Raw) }
    Remove-Item -LiteralPath $outFile, $errFile -Force -ErrorAction SilentlyContinue
    New-Object psobject -Property @{
        ExitCode = $p.ExitCode
        StdOut   = $out
        StdErr   = $err
        Text     = (($out + "`n" + $err).Trim())
    }
}

function Add-Result {
    param([string]$Name, [bool]$Ok, [string]$Detail)
    [void]$script:Results.Add((New-Object psobject -Property @{ Name = $Name; Ok = $Ok; Detail = $Detail }))
    if (-not $Quiet) {
        if ($Ok) { Write-Host ("[PASS] {0}  {1}" -f $Name, $Detail) -ForegroundColor Green }
        else     { Write-Host ("[FAIL] {0}  {1}" -f $Name, $Detail) -ForegroundColor Red }
    }
}

function Get-VersionString {
    param([string]$Text, [string]$Pattern)
    $m = [regex]::Match($Text, $Pattern, 'IgnoreCase')
    if ($m.Success) { return $m.Groups[1].Value }
    return $null
}

function Test-MinVersion {
    param([string]$Actual, [version]$Min)
    if (-not $Actual) { return $false }
    try { return ([version]$Actual -ge $Min) } catch { return $false }
}

function Pick {
    param($Value, $Fallback)
    if ($null -ne $Value -and "$Value" -ne '') { return $Value }
    return $Fallback
}

# ------------------------------------------------------------------ 0) LLVM ----
$clangBin = $null
foreach ($cand in @(
    (Join-Path $ToolsRoot 'VC\Tools\Llvm\x64\bin'),
    (Join-Path $ToolsRoot 'VC\Tools\Llvm\bin')
)) {
    if (Test-Path -LiteralPath (Join-Path $cand 'clang-cl.exe')) { $clangBin = $cand; break }
}

if (-not $clangBin) {
    if ($CheckOnly) {
        Add-Result 'LLVM/clang-cl 载荷' $false "未解包：$ToolsRoot\VC\Tools\Llvm\x64\bin\clang-cl.exe 不存在（-CheckOnly 不执行解包）"
    }
    elseif (-not (Test-Path -LiteralPath $ClangVsix)) {
        Add-Result 'LLVM/clang-cl 载荷' $false "缺少 $ClangVsix；请先下载 Microsoft.VisualStudio.VC.Llvm.Clang 的 payload.vsix"
    }
    else {
        $size = (Get-Item -LiteralPath $ClangVsix).Length
        if (-not $Quiet) { Write-Host ("解包 LLVM 载荷（{0:N0} 字节），可能需要数分钟……" -f $size) -ForegroundColor Yellow }
        $tmp = Join-Path $WorkRoot '_llvm-extract'
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $tmp | Out-Null
        & tar.exe -xf $ClangVsix -C $tmp
        if ($LASTEXITCODE -ne 0) { throw "tar 解包失败（exit=$LASTEXITCODE）：$ClangVsix" }
        & robocopy.exe (Join-Path $tmp 'Contents') $ToolsRoot /E /NFL /NDL /NJH /NJS /R:1 /W:1 | Out-Null
        if (-not (Test-Path -LiteralPath (Join-Path $ToolsRoot 'VC\Tools\Llvm\x64\bin\clang-cl.exe'))) {
            throw "解包后仍未找到 clang-cl.exe，请检查载荷结构：$tmp\Contents"
        }
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
        $clangBin = Join-Path $ToolsRoot 'VC\Tools\Llvm\x64\bin'
        Add-Result 'LLVM/clang-cl 载荷' $true "已解包到 $clangBin"
    }
}

# ---------------------------------------------------------- 1) 注入环境 ----
$envScript = Join-Path $PSScriptRoot 'env.ps1'
& $envScript -Quiet -Force

if (-not $Quiet) {
    Write-Host ''
    Write-Host '== xxhh_edi 便携工具链自检 ==' -ForegroundColor Cyan
    Write-Host ''
}

# -------------------------------------------------------- 2) 编译器/工具 ----
$msvcVersion = $env:XXHH_MSVC_VERSION
$sdkVersion  = $env:XXHH_SDK_VERSION
$clExe       = Join-Path $ToolsRoot ("VC\Tools\MSVC\$msvcVersion\bin\Hostx64\x64\cl.exe")
$cmakeExe    = Join-Path $ToolsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninjaExe    = Join-Path $ToolsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$clangExe    = $null
$lldExe      = $null
if ($clangBin) {
    $clangExe = Join-Path $clangBin 'clang-cl.exe'
    $lldExe   = Join-Path $clangBin 'lld-link.exe'
}

# cl.exe：无参数时打印版本横幅到 stderr，退出码 0
if (Test-Path -LiteralPath $clExe) {
    $r = Invoke-Capture -Exe $clExe
    $clVer = Get-VersionString $r.Text 'Version (19\.\d+\.\d+)'
    Add-Result 'MSVC cl.exe' ([bool]$clVer) ("{0}  {1}" -f (Pick $clVer '未识别版本'), $clExe)
} else {
    Add-Result 'MSVC cl.exe' $false "未找到 $clExe"
}

# clang-cl：要求 MSVC 前端（Endstone CMakeLists 硬性检查）
if ($clangExe -and (Test-Path -LiteralPath $clangExe)) {
    $r = Invoke-Capture -Exe $clangExe -Arguments @('--version')
    $clangVer = Get-VersionString $r.Text 'clang version\s+(\d+\.\d+\.\d+)'
    $clangTgt = Get-VersionString $r.Text 'Target:\s+(\S+)'
    $ok = ($r.ExitCode -eq 0) -and [bool]$clangVer -and ($clangTgt -match 'msvc')
    Add-Result 'clang-cl（MSVC 前端）' $ok ("{0} target={1}" -f (Pick $clangVer $r.Text), $clangTgt)
} else {
    Add-Result 'clang-cl（MSVC 前端）' $false '未找到 clang-cl.exe'
}

# lld-link
if ($lldExe -and (Test-Path -LiteralPath $lldExe)) {
    $r = Invoke-Capture -Exe $lldExe -Arguments @('--version')
    if ($r.ExitCode -ne 0) { $r = Invoke-Capture -Exe $lldExe -Arguments @('/?') }
    $lldVer = Get-VersionString $r.Text '(?:LLD|LLD Linker)\s+(\d+\.\d+\.\d+)'
    Add-Result 'lld-link' ([bool]$lldVer) ("{0}  {1}" -f (Pick $lldVer $r.Text), $lldExe)
} else {
    Add-Result 'lld-link' $false '未找到 lld-link.exe'
}

# CMake >= 3.29
if (Test-Path -LiteralPath $cmakeExe) {
    $r = Invoke-Capture -Exe $cmakeExe -Arguments @('--version')
    $cmakeVer = Get-VersionString $r.Text 'cmake version\s+(\d+\.\d+\.\d+)'
    $ok = Test-MinVersion $cmakeVer ([version]'3.29.0')
    Add-Result 'CMake >= 3.29' $ok ("{0}  {1}" -f (Pick $cmakeVer (($r.Text -split '\r?\n')[0])), $cmakeExe)
} else {
    Add-Result 'CMake >= 3.29' $false "未找到 $cmakeExe"
}

# Ninja
if (Test-Path -LiteralPath $ninjaExe) {
    $r = Invoke-Capture -Exe $ninjaExe -Arguments @('--version')
    $ninjaVer = ($r.StdOut + $r.StdErr).Trim()
    $ok = Test-MinVersion $ninjaVer ([version]'1.11.0')
    Add-Result 'Ninja' $ok ("{0}  {1}" -f $ninjaVer, $ninjaExe)
} else {
    Add-Result 'Ninja' $false "未找到 $ninjaExe"
}

# Windows SDK 头文件 + rc.exe（clang-cl 编译 DLL 需要）
$sdkRoot  = Join-Path $ToolsRoot 'Windows Kits\10'
$sdkIncOk = (Test-Path -LiteralPath (Join-Path $sdkRoot "Include\$sdkVersion\um\windows.h")) -and
            (Test-Path -LiteralPath (Join-Path $sdkRoot "Include\$sdkVersion\ucrt\stdio.h"))
$rcExe    = Join-Path $sdkRoot "bin\$sdkVersion\x64\rc.exe"
$rcOk     = Test-Path -LiteralPath $rcExe
Add-Result 'Windows SDK 头文件/工具' ([bool]($sdkIncOk -and $rcOk)) ("SDK {0}: windows.h={1}, rc.exe={2}" -f $sdkVersion, $sdkIncOk, $rcOk)

# --------------------------------------------------- 3) 编译 hello.dll ----
$helloOk  = $false
$helloDll = $null
$helloDir = Join-Path $WorkRoot 'hello-clang'
if ($clangExe -and (Test-Path -LiteralPath $clangExe)) {
    New-Item -ItemType Directory -Force -Path $helloDir | Out-Null
    $helloCpp = Join-Path $helloDir 'hello.cpp'
    $src = @'
#include <cstdint>
#include <string>

#if defined(_MSVC_LANG)
static_assert(_MSVC_LANG >= 202002L, "xxhh_edi requires C++20");
#else
static_assert(__cplusplus >= 202002L, "xxhh_edi requires C++20");
#endif

extern "C" __declspec(dllexport) int xxhh_hello(char* out, int capacity) {
    const std::string msg = "hello from clang-cl C++20";
    if (capacity <= static_cast<int>(msg.size())) {
        return -1;
    }
    msg.copy(out, msg.size());
    out[msg.size()] = '\0';
    return static_cast<int>(msg.size());
}

extern "C" __declspec(dllexport) std::uint64_t xxhh_square(std::uint64_t v) {
    return v * v;
}
'@
    Set-Content -LiteralPath $helloCpp -Value $src -Encoding ASCII

    $helloDll = Join-Path $helloDir 'hello.dll'
    if (Test-Path -LiteralPath $helloDll) { Remove-Item -LiteralPath $helloDll -Force }
    $args = @(
        '/nologo', '/std:c++20', '/O2', '/EHsc', '/MD',
        '/D_ITERATOR_DEBUG_LEVEL=0', '/DNDEBUG',
        '/LD', $helloCpp, "/Fe:$helloDll",
        '-fuse-ld=lld'
    )
    $r = Invoke-Capture -Exe $clangExe -Arguments $args
    $built = (Test-Path -LiteralPath $helloDll) -and ((Get-Item -LiteralPath $helloDll).Length -gt 0)
    if ($built) {
        $bytes = [System.IO.File]::ReadAllBytes($helloDll)
        $mz = ($bytes.Length -ge 2 -and $bytes[0] -eq 0x4D -and $bytes[1] -eq 0x5A)
        $dumpbin = Join-Path $ToolsRoot ("VC\Tools\MSVC\$msvcVersion\bin\Hostx64\x64\dumpbin.exe")
        $expOk = $false
        if (Test-Path -LiteralPath $dumpbin) {
            $d = Invoke-Capture -Exe $dumpbin -Arguments @('/nologo', '/exports', $helloDll)
            $expOk = ($d.Text -match 'xxhh_hello')
        }
        $helloOk = [bool]($mz -and $expOk)
        Add-Result 'clang-cl 编译 Release hello.dll' $helloOk ("{0}  {1:N0} 字节  MZ={2}  导出 xxhh_hello={3}" -f $helloDll, (Get-Item -LiteralPath $helloDll).Length, $mz, $expOk)
        if (-not $helloOk) { Write-Host $r.Text -ForegroundColor DarkYellow }
    } else {
        Add-Result 'clang-cl 编译 Release hello.dll' $false ("编译失败：`n{0}" -f $r.Text)
    }
} else {
    Add-Result 'clang-cl 编译 Release hello.dll' $false 'clang-cl 不可用'
}

# ---------------------------------- 4) CMake + Ninja + clang-cl 端到端 ----
$cmakeOk  = $false
$cmakeDll = $null
if ($helloOk -and (Test-Path -LiteralPath $cmakeExe) -and (Test-Path -LiteralPath $ninjaExe)) {
    $projDir  = Join-Path $WorkRoot 'cmake-project'
    $buildDir = Join-Path $WorkRoot 'cmake-build'
    New-Item -ItemType Directory -Force -Path $projDir | Out-Null
    if (Test-Path -LiteralPath $buildDir) { Remove-Item -LiteralPath $buildDir -Recurse -Force }
    $cmakeLists = @'
cmake_minimum_required(VERSION 3.29)
project(xxhh_toolchain_selftest LANGUAGES CXX)

add_library(hello SHARED hello.cpp)
target_compile_features(hello PRIVATE cxx_std_20)
target_compile_definitions(hello PRIVATE _ITERATOR_DEBUG_LEVEL=0 NDEBUG)
set_target_properties(hello PROPERTIES PREFIX "" OUTPUT_NAME "hello")
'@
    Set-Content -LiteralPath (Join-Path $projDir 'CMakeLists.txt') -Value $cmakeLists -Encoding ASCII
    Copy-Item -LiteralPath (Join-Path $helloDir 'hello.cpp') -Destination (Join-Path $projDir 'hello.cpp') -Force

    $cfgArgs = @(
        '-S', $projDir, '-B', $buildDir, '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_C_COMPILER=clang-cl', '-DCMAKE_CXX_COMPILER=clang-cl',
        '-DCMAKE_C_COMPILER_FRONTEND_VARIANT=MSVC', '-DCMAKE_CXX_COMPILER_FRONTEND_VARIANT=MSVC',
        '-DCMAKE_LINKER=lld-link', "-DCMAKE_MAKE_PROGRAM=$ninjaExe",
        ("-DCMAKE_RC_COMPILER=" + ($rcExe -replace '\\', '/'))
    )
    $cfg = Invoke-Capture -Exe $cmakeExe -Arguments $cfgArgs
    if ($cfg.ExitCode -eq 0) {
        $bld = Invoke-Capture -Exe $cmakeExe -Arguments @('--build', $buildDir, '--config', 'Release')
        $found = Get-ChildItem -LiteralPath $buildDir -Filter 'hello.dll' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        $cmakeDll = Pick $found.FullName $null
        $cmakeOk = ($bld.ExitCode -eq 0) -and [bool]$cmakeDll
        Add-Result 'CMake+Ninja 端到端构建 (Release)' $cmakeOk ("dll={0}" -f (Pick $cmakeDll '未生成'))
        if (-not $cmakeOk) { Write-Host ($cfg.Text + "`n" + $bld.Text) -ForegroundColor DarkYellow }
    } else {
        Add-Result 'CMake+Ninja 端到端构建 (Release)' $false ("configure 失败：`n{0}" -f $cfg.Text)
    }
} else {
    Add-Result 'CMake+Ninja 端到端构建 (Release)' $false '前置 hello.dll 编译未通过，跳过'
}

# ------------------------------------------------------- 5) 清单输出 ----
$failed = @($script:Results | Where-Object { -not $_.Ok })
try {
    $clDetail    = ($script:Results | Where-Object { $_.Name -eq 'MSVC cl.exe' } | Select-Object -First 1).Detail
    $clangDetail = ($script:Results | Where-Object { $_.Name -eq 'clang-cl（MSVC 前端）' } | Select-Object -First 1).Detail
    $lldDetail   = ($script:Results | Where-Object { $_.Name -eq 'lld-link' } | Select-Object -First 1).Detail
    $cmakeDetail = ($script:Results | Where-Object { $_.Name -eq 'CMake >= 3.29' } | Select-Object -First 1).Detail
    $manifestObj = [ordered]@{
        generatedAt = (Get-Date).ToString('o')
        root        = $ToolsRoot
        msvc        = [ordered]@{
            version   = $msvcVersion
            clVersion = (Get-Item -LiteralPath $clExe -ErrorAction SilentlyContinue).VersionInfo.FileVersion
            bin       = "$ToolsRoot\VC\Tools\MSVC\$msvcVersion\bin\Hostx64\x64"
            include   = "$ToolsRoot\VC\Tools\MSVC\$msvcVersion\include"
            lib       = "$ToolsRoot\VC\Tools\MSVC\$msvcVersion\lib\x64"
        }
        sdk         = [ordered]@{ version = $sdkVersion; root = $sdkRoot }
        llvm        = [ordered]@{
            bin    = $clangBin
            clang  = (Pick (($clangDetail -split '\s+')[0]) $null)
            lld    = (Pick (($lldDetail -split '\s+')[0]) $null)
        }
        cmake       = [ordered]@{ exe = $cmakeExe; version = (Pick (($cmakeDetail -split '\s+')[0]) $null) }
        ninja       = [ordered]@{ exe = $ninjaExe }
        helloDll    = $helloDll
        cmakeDll    = $cmakeDll
    }
    $manifestDir = Split-Path -Parent $ToolchainManifest
    if (-not (Test-Path -LiteralPath $manifestDir)) { New-Item -ItemType Directory -Force -Path $manifestDir | Out-Null }
    $manifestObj | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $ToolchainManifest -Encoding UTF8
} catch {
    Write-Host ("警告：写入清单失败：{0}" -f $_.Exception.Message) -ForegroundColor Yellow
}

if (-not $Quiet) {
    Write-Host ''
    $passed = $script:Results.Count - $failed.Count
    if ($failed.Count) {
        Write-Host ("结果：{0}/{1} 通过" -f $passed, $script:Results.Count) -ForegroundColor Red
        foreach ($f in $failed) { Write-Host ("  - {0}: {1}" -f $f.Name, $f.Detail) -ForegroundColor Red }
    } else {
        Write-Host ("结果：{0}/{1} 全部通过" -f $passed, $script:Results.Count) -ForegroundColor Green
        Write-Host "工具链就绪：MSVC v143 + Windows SDK + clang-cl + lld-link + CMake + Ninja（便携目录 D:\C++\vs，系统 PATH 未改动）" -ForegroundColor Green
        Write-Host ("清单：{0}" -f $ToolchainManifest) -ForegroundColor DarkGray
    }
    Write-Host ''
}

if ($failed.Count) { exit 1 } else { exit 0 }