#Requires -Version 5.1
<#
.SYNOPSIS
    Contract checker for the xxhh_edi plugin.

.DESCRIPTION
    Verifies that docs/architecture.md and include/edi/** agree with the frozen
    contract in include/edi/core/contract.h, that every contract header is
    self-contained, and (when a C++ compiler is available) that every header
    compiles on its own.

.PARAMETER Root
    Repository root (the folder that contains docs/ and include/).
    Defaults to the parent folder of this script.

.PARAMETER Strict
    Treat a missing C++ compiler as a failure instead of a warning.

.PARAMETER Verbose
    Print every check, including passing ones.
#>
[CmdletBinding()]
param(
    [string]$Root = "",
    [switch]$Strict
)

$ErrorActionPreference = "Stop"
$script:Failures = New-Object System.Collections.Generic.List[string]
$script:Checks = 0
$script:VerifyLog = New-Object System.Collections.Generic.List[string]

function Write-Check([string]$Message) {
    $script:Checks++
    if ($VerbosePreference -ne "SilentlyContinue") {
        Write-Output "  ok   $Message"
    }
}

function Add-Failure([string]$Message) {
    $script:Failures.Add($Message) | Out-Null
    Write-Output "FAIL   $Message"
}

function Read-Utf8([string]$Path) {
    return [System.IO.File]::ReadAllText($Path, [System.Text.Encoding]::UTF8)
}

function Unquote([string]$Value) {
    return $Value.Trim().Trim('`').Trim()
}

function Split-TableRow([string]$Line) {
    $inner = $Line.Trim()
    if ($inner.StartsWith("|")) { $inner = $inner.Substring(1) }
    if ($inner.EndsWith("|")) { $inner = $inner.Substring(0, $inner.Length - 1) }
    $sentinel = [string][char]0x1F
    $inner = $inner.Replace('\|', $sentinel)
    $cells = @()
    foreach ($cell in $inner.Split('|')) {
        $cells += $cell.Trim().Replace($sentinel, '|')
    }
    return , $cells
}

function Get-Between([string]$Text, [string]$StartMarker, [string]$EndMarker) {
    $start = $Text.IndexOf($StartMarker, [System.StringComparison]::Ordinal)
    if ($start -lt 0) { return $null }
    $start += $StartMarker.Length
    $end = $Text.IndexOf($EndMarker, $start, [System.StringComparison]::Ordinal)
    if ($end -lt 0) { return $Text.Substring($start) }
    return $Text.Substring($start, $end - $start)
}

function ConvertTo-DefaultToken([string]$EnumValue) {
    switch ($EnumValue) {
        "True" { return "true" }
        "False" { return "false" }
        "Operator" { return "op" }
        "NotOperator" { return "not_op" }
        "Console" { return "console" }
        default { return "unknown($EnumValue)" }
    }
}

function ConvertTo-ExecutorToken([string]$PlayerOnly, [string]$ConsoleAllowed) {
    if ($PlayerOnly -eq "true" -and $ConsoleAllowed -eq "false") { return "玩家" }
    if ($PlayerOnly -eq "false" -and $ConsoleAllowed -eq "true") { return "控制台+玩家" }
    if ($PlayerOnly -eq "true" -and $ConsoleAllowed -eq "true") { return "玩家+控制台" }
    return "无"
}

# ---------------------------------------------------------------------------
# Locate the repository root
# ---------------------------------------------------------------------------
if ([string]::IsNullOrWhiteSpace($Root)) {
    $Root = Split-Path -Parent $PSScriptRoot
}
$Root = [System.IO.Path]::GetFullPath($Root)

Write-Output "xxhh_edi contract check"
Write-Output "root: $Root"

$contractPath = Join-Path $Root "include/edi/core/contract.h"
$docPath = Join-Path $Root "docs/architecture.md"
$umbrellaPath = Join-Path $Root "include/edi/edi.hpp"
$toolsPath = Join-Path $Root "tools/check-contract.ps1"

foreach ($required in @($contractPath, $docPath, $umbrellaPath, $toolsPath)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        Add-Failure "missing required file: $required"
    }
}
if ($script:Failures.Count -gt 0) {
    Write-Output ""
    Write-Output "RESULT: FAIL ($($script:Failures.Count) problem(s))"
    exit 1
}
Write-Check "required files exist"

$contractText = Read-Utf8 $contractPath
$docText = Read-Utf8 $docPath
$versionText = Read-Utf8 (Join-Path $Root "include/edi/version.h")

# ---------------------------------------------------------------------------
# Document structure
# ---------------------------------------------------------------------------
$sections = @(
    "## 1. 范围与运行环境",
    "## 2. 模块边界与依赖",
    "## 3. 命令与权限",
    "## 4. SQLite 数据契约",
    "## 5. 事件清单",
    "## 6. 表单交互",
    "## 7. 线程模型",
    "## 8. 构建与部署",
    "## 9. 配置（config.toml）",
    "## 10. 六模块详细契约",
    "## 11. 消息键与 i18n",
    "## 12. 风险与待验证清单"
)
foreach ($section in $sections) {
    if ($docText.IndexOf($section, [System.StringComparison]::Ordinal) -lt 0) {
        Add-Failure "architecture.md is missing section: $section"
    }
}
if ($script:Failures.Count -eq 0) { Write-Check "all required document sections are present" }

$moduleSections = @(
    @("### 10.1", "### 10.2", "teleport"),
    @("### 10.2", "### 10.3", "home"),
    @("### 10.3", "### 10.4", "economy"),
    @("### 10.4", "### 10.5", "shop"),
    @("### 10.5", "### 10.6", "suicide"),
    @("### 10.6", "## 11.", "menu")
)
$moduleKeywords = @("命令", "权限", "数据表", "事件", "表单")
foreach ($moduleSection in $moduleSections) {
    $startMarker = $moduleSection[0]
    $endMarker = $moduleSection[1]
    $moduleName = $moduleSection[2]
    $body = Get-Between $docText $startMarker $endMarker
    if ($null -eq $body) {
        Add-Failure "architecture.md is missing module section: $startMarker ($moduleName)"
        continue
    }
    foreach ($keyword in $moduleKeywords) {
        if ($body.IndexOf($keyword, [System.StringComparison]::Ordinal) -lt 0) {
            Add-Failure "module section $startMarker ($moduleName) does not mention: $keyword"
        }
    }
}
if ($script:Failures.Count -eq 0) { Write-Check "six module sections contain command/permission/data/event/form coverage" }

# ---------------------------------------------------------------------------
# Parse kCommands from the contract header
# ---------------------------------------------------------------------------
$commandPattern = '(?s)\{\s*\.name\s*=\s*"(?<name>[^"]+)"\s*,\s*\.aliases\s*=\s*"(?<aliases>[^"]*)"\s*,\s*\.usage\s*=\s*"(?<usage>[^"]*)"\s*,\s*\.description\s*=\s*"(?<description>[^"]*)"\s*,\s*\.permission\s*=\s*"(?<permission>[^"]*)"\s*,\s*\.default_value\s*=\s*PermissionDefault::(?<default>\w+)\s*,\s*\.module\s*=\s*ModuleId::(?<module>\w+)\s*,\s*\.player_only\s*=\s*(?<playeronly>true|false)\s*,\s*\.console_allowed\s*=\s*(?<console>true|false)\s*,\s*\.cooldown_seconds\s*=\s*(?<cooldown>\d+)\s*,\s*\.warmup_seconds\s*=\s*(?<warmup>\d+)\s*,?\s*\}'
$commandMatches = [regex]::Matches($contractText, $commandPattern)
if ($commandMatches.Count -eq 0) {
    Add-Failure "could not parse any CommandSpec entry from contract.h"
}
$headerCommands = @{}
foreach ($match in $commandMatches) {
    $name = $match.Groups["name"].Value
    if ($headerCommands.ContainsKey($name)) {
        Add-Failure "duplicate command in contract.h: $name"
        continue
    }
    $headerCommands[$name] = [pscustomobject]@{
        Name        = $name
        Aliases     = $match.Groups["aliases"].Value
        Usage       = $match.Groups["usage"].Value
        Permission  = $match.Groups["permission"].Value
        Default     = ConvertTo-DefaultToken $match.Groups["default"].Value
        Module      = $match.Groups["module"].Value
        PlayerOnly  = $match.Groups["playeronly"].Value
        Console     = $match.Groups["console"].Value
        Cooldown    = $match.Groups["cooldown"].Value
        Warmup      = $match.Groups["warmup"].Value
        Executor    = ConvertTo-ExecutorToken $match.Groups["playeronly"].Value $match.Groups["console"].Value
        RowCooldown = "$($match.Groups["cooldown"].Value)/$($match.Groups["warmup"].Value)"
    }
}
Write-Check "parsed $($headerCommands.Count) CommandSpec entries"

# static_assert counts must match what was parsed
$commandCountMatch = [regex]::Match($contractText, 'sizeof\(kCommands\)\s*/\s*sizeof\(kCommands\[0\]\)\s*==\s*(\d+)')
if (-not $commandCountMatch.Success) {
    Add-Failure "contract.h has no static_assert for the command count"
}
elseif ([int]$commandCountMatch.Groups[1].Value -ne $headerCommands.Count) {
    Add-Failure "static_assert command count $($commandCountMatch.Groups[1].Value) != parsed $($headerCommands.Count)"
}
else {
    Write-Check "command static_assert matches parsed entries"
}

# ---------------------------------------------------------------------------
# Parse the command table from the document (section 3.1 only)
# ---------------------------------------------------------------------------
$commandTableBody = Get-Between $docText "### 3.1 命令总表" "### 3.2"
if ($null -eq $commandTableBody) {
    Add-Failure "could not locate the command table (### 3.1)"
}
$docCommands = @{}
$docCommandRows = 0
if ($null -ne $commandTableBody) {
    foreach ($line in ($commandTableBody -split "`r?`n")) {
        $trimmed = $line.Trim()
        if (-not $trimmed.StartsWith("| ``/")) { continue }
        $cells = Split-TableRow $trimmed
        if ($cells.Count -ne 8) {
            Add-Failure "command table row has $($cells.Count) columns (expected 8): $trimmed"
            continue
        }
        $docCommandRows++
        $commandName = (Unquote $cells[0]).TrimStart('/')
        if ($docCommands.ContainsKey($commandName)) {
            Add-Failure "duplicate command row in architecture.md: $commandName"
            continue
        }
        $docCommands[$commandName] = [pscustomobject]@{
            Aliases     = if ($cells[1].Trim() -eq "-") { "" } else { Unquote $cells[1] }
            Module      = $cells[2].Trim()
            Usage       = Unquote $cells[3]
            Permission  = if ($cells[4].Trim() -eq "-") { "" } else { Unquote $cells[4] }
            Default     = $cells[5].Trim()
            Executor    = $cells[6].Trim()
            RowCooldown = $cells[7].Trim()
        }
    }
}
Write-Check "parsed $docCommandRows command rows from architecture.md"

if ($docCommandRows -ne $headerCommands.Count) {
    Add-Failure "command table has $docCommandRows rows but contract.h declares $($headerCommands.Count) commands"
}

foreach ($name in $headerCommands.Keys) {
    if (-not $docCommands.ContainsKey($name)) {
        Add-Failure "command '$name' is in contract.h but missing from the section 3.1 table"
        continue
    }
    $header = $headerCommands[$name]
    $doc = $docCommands[$name]
    foreach ($field in @("Aliases", "Module", "Usage", "Permission", "Default", "Executor", "RowCooldown")) {
        if ($header.$field -ne $doc.$field) {
            Add-Failure "command '$name' field '$field': header='$($header.$field)' doc='$($doc.$field)'"
        }
    }
}
foreach ($name in $docCommands.Keys) {
    if (-not $headerCommands.ContainsKey($name)) {
        Add-Failure "command '$name' is documented but not declared in contract.h"
    }
}
if ($script:Failures.Count -eq 0) { Write-Check "command table matches contract.h field by field" }

# alias uniqueness
$aliasOwners = @{}
foreach ($name in $headerCommands.Keys) {
    $header = $headerCommands[$name]
    if ([string]::IsNullOrEmpty($header.Aliases)) { continue }
    foreach ($alias in $header.Aliases.Split('|')) {
        if ($aliasOwners.ContainsKey($alias)) {
            Add-Failure "alias '$alias' is declared by both '$($aliasOwners[$alias])' and '$name'"
        }
        else {
            $aliasOwners[$alias] = $name
        }
        if ($headerCommands.ContainsKey($alias)) {
            Add-Failure "alias '$alias' collides with command name '$alias'"
        }
    }
}
Write-Check "aliases are unique and never shadow a command name"

# BDS already provides /tp; declaring it again makes the loader log a conflict.
if ($headerCommands.ContainsKey("tp")) {
    Add-Failure "contract.h must not declare command 'tp' (BDS provides the built-in /tp command)"
}
else {
    Write-Check "obsolete command 'tp' is not declared"
}

# ---------------------------------------------------------------------------
# Parse kPermissions from the contract header
# ---------------------------------------------------------------------------
$permissionPattern = '(?s)\{\s*\.node\s*=\s*"(?<node>[^"]+)"\s*,\s*\.description\s*=\s*"(?<description>[^"]+)"\s*,\s*\.default_value\s*=\s*PermissionDefault::(?<default>\w+)\s*,\s*\.module\s*=\s*ModuleId::(?<module>\w+)\s*,?\s*\}'
$permissionMatches = [regex]::Matches($contractText, $permissionPattern)
if ($permissionMatches.Count -eq 0) {
    Add-Failure "could not parse any PermissionSpec entry from contract.h"
}
$headerPermissions = @{}
foreach ($match in $permissionMatches) {
    $node = $match.Groups["node"].Value
    if ($headerPermissions.ContainsKey($node)) {
        Add-Failure "duplicate permission in contract.h: $node"
        continue
    }
    $headerPermissions[$node] = [pscustomobject]@{
        Node    = $node
        Default = ConvertTo-DefaultToken $match.Groups["default"].Value
        Module  = $match.Groups["module"].Value
    }
}
Write-Check "parsed $($headerPermissions.Count) PermissionSpec entries"

$permissionCountMatch = [regex]::Match($contractText, 'sizeof\(kPermissions\)\s*/\s*sizeof\(kPermissions\[0\]\)\s*==\s*(\d+)')
if (-not $permissionCountMatch.Success) {
    Add-Failure "contract.h has no static_assert for the permission count"
}
elseif ([int]$permissionCountMatch.Groups[1].Value -ne $headerPermissions.Count) {
    Add-Failure "static_assert permission count $($permissionCountMatch.Groups[1].Value) != parsed $($headerPermissions.Count)"
}
else {
    Write-Check "permission static_assert matches parsed entries"
}

if ($headerPermissions.ContainsKey("xxhh_edi.command.tp")) {
    Add-Failure "contract.h must not declare permission 'xxhh_edi.command.tp'"
}
else {
    Write-Check "obsolete permission 'xxhh_edi.command.tp' is not declared"
}

$permissionTableBody = Get-Between $docText "### 3.3 权限总表" "### 3.4"
if ($null -eq $permissionTableBody) {
    Add-Failure "could not locate the permission table (### 3.3)"
}
$docPermissions = @{}
$docPermissionRows = 0
if ($null -ne $permissionTableBody) {
    foreach ($line in ($permissionTableBody -split "`r?`n")) {
        $trimmed = $line.Trim()
        if (-not $trimmed.StartsWith("| ``xxhh_edi.")) { continue }
        $cells = Split-TableRow $trimmed
        if ($cells.Count -ne 4) {
            Add-Failure "permission table row has $($cells.Count) columns (expected 4): $trimmed"
            continue
        }
        $docPermissionRows++
        $node = Unquote $cells[0]
        if ($docPermissions.ContainsKey($node)) {
            Add-Failure "duplicate permission row in architecture.md: $node"
            continue
        }
        $docPermissions[$node] = [pscustomobject]@{
            Default = $cells[1].Trim()
            Module  = $cells[2].Trim()
            Notice  = $cells[3].Trim()
        }
    }
}
Write-Check "parsed $docPermissionRows permission rows from architecture.md"

if ($docPermissionRows -ne $headerPermissions.Count) {
    Add-Failure "permission table has $docPermissionRows rows but contract.h declares $($headerPermissions.Count) permissions"
}
foreach ($node in $headerPermissions.Keys) {
    if (-not $docPermissions.ContainsKey($node)) {
        Add-Failure "permission '$node' is in contract.h but missing from the section 3.3 table"
        continue
    }
    $header = $headerPermissions[$node]
    $doc = $docPermissions[$node]
    if ($header.Default -ne $doc.Default) {
        Add-Failure "permission '$node' default: header='$($header.Default)' doc='$($doc.Default)'"
    }
    if ($header.Module -ne $doc.Module) {
        Add-Failure "permission '$node' module: header='$($header.Module)' doc='$($doc.Module)'"
    }
    if ([string]::IsNullOrWhiteSpace($doc.Notice)) {
        Add-Failure "permission '$node' has an empty description in architecture.md"
    }
}
foreach ($node in $docPermissions.Keys) {
    if (-not $headerPermissions.ContainsKey($node)) {
        Add-Failure "permission '$node' is documented but not declared in contract.h"
    }
}
if ($script:Failures.Count -eq 0) { Write-Check "permission table matches contract.h field by field" }

foreach ($name in $headerCommands.Keys) {
    $permission = $headerCommands[$name].Permission
    if ([string]::IsNullOrEmpty($permission)) { continue }
    if (-not $headerPermissions.ContainsKey($permission)) {
        Add-Failure "command '$name' requires undeclared permission '$permission'"
    }
}
Write-Check "every command permission is declared"

# ---------------------------------------------------------------------------
# Table names and event names
# ---------------------------------------------------------------------------
$tableMatches = [regex]::Matches($contractText, 'inline constexpr std::string_view kTable\w+\s*=\s*"([^"]+)"')
if ($tableMatches.Count -eq 0) { Add-Failure "could not parse table name constants from contract.h" }
foreach ($match in $tableMatches) {
    $table = $match.Groups[1].Value
    if ($docText.IndexOf("``$table``", [System.StringComparison]::Ordinal) -lt 0) {
        Add-Failure "table '$table' is declared in contract.h but not documented in architecture.md"
    }
}
Write-Check "all declared tables are documented"

$eventMatches = [regex]::Matches($contractText, 'EventKindSpec\{EventKind::\w+\s*,\s*"([^"]+)"')
if ($eventMatches.Count -eq 0) { Add-Failure "could not parse event specs from contract.h" }
foreach ($match in $eventMatches) {
    $eventName = $match.Groups[1].Value
    if ($docText.IndexOf($eventName, [System.StringComparison]::Ordinal) -lt 0) {
        Add-Failure "event '$eventName' is declared in contract.h but not documented in architecture.md"
    }
}
Write-Check "all declared events are documented"

# ---------------------------------------------------------------------------
# Core constants sanity
# ---------------------------------------------------------------------------
if ($versionText -notmatch 'kEndstoneApiVersion\s*=\s*"0\.11"') {
    Add-Failure 'version.h must pin Endstone API version "0.11"'
}
if ($contractText -notmatch 'kSchemaVersion\s*=\s*1\b' -and $contractText -notmatch 'kSchemaVersion\s*=\s*1;') {
    Add-Failure 'contract.h must declare kSchemaVersion = 1'
}
if ($versionText -notmatch 'kPluginName\s*=\s*"xxhh_edi"') {
    Add-Failure 'version.h must declare plugin name "xxhh_edi"'
}
Write-Check "API version, schema version and plugin name are pinned"

# ---------------------------------------------------------------------------
# Header self-containment (structural)
# ---------------------------------------------------------------------------
$includeRoot = Join-Path $Root "include"
$headers = @(Get-ChildItem -LiteralPath $includeRoot -Recurse -File -Filter "*.h" | Sort-Object FullName)
if ($headers.Count -eq 0) { Add-Failure "no headers found under include/edi" }

$headerViolations = 0
foreach ($header in $headers) {
    $relative = $header.FullName.Substring($includeRoot.Length + 1).Replace('\', '/')
    $text = Read-Utf8 $header.FullName
    if ($text -notmatch '(?m)^#pragma once\s*$') {
        Add-Failure "header lacks '#pragma once': $relative"
        $headerViolations++
    }
    if ($text -match '(?m)^\s*#\s*include\s*[<"]\s*(endstone/|src/|third_party/)') {
        Add-Failure "header must not include SDK/third-party/implementation headers: $relative"
        $headerViolations++
    }
    foreach ($m in [regex]::Matches($text, '(?m)^\s*#\s*include\s+"(edi/[^"]+)"')) {
        $target = Join-Path $includeRoot $m.Groups[1].Value
        if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
            Add-Failure "header '$relative' includes missing edi header '$($m.Groups[1].Value)'"
            $headerViolations++
        }
    }
}
if ($headerViolations -eq 0) { Write-Check "all $($headers.Count) headers are structurally self-contained" }

# ---------------------------------------------------------------------------
# Optional: compile every header on its own
# ---------------------------------------------------------------------------
function Find-CppCompiler {
    foreach ($candidate in @("clang-cl", "cl", "clang++", "g++")) {
        $cmd = Get-Command $candidate -ErrorAction SilentlyContinue
        if ($null -ne $cmd) { return $cmd.Source }
    }
    return $null
}

function Test-HeaderCompiles([string]$Compiler, [string]$IncludeDir, [string]$HeaderRel) {
    $tempFile = Join-Path $env:TEMP ("edi_header_" + [guid]::NewGuid().ToString("N") + ".cpp")
    $source = "#include `"$HeaderRel`"`nint main() { return 0; }`n"
    [System.IO.File]::WriteAllText($tempFile, $source, (New-Object System.Text.UTF8Encoding($false)))
    $compilerName = [System.IO.Path]::GetFileNameWithoutExtension($Compiler).ToLowerInvariant()
    try {
        if ($compilerName -like "clang-cl*" -or $compilerName -eq "cl") {
            $arguments = @("/nologo", "/Zs", "/std:c++20", "/EHsc", "/I", $IncludeDir, $tempFile)
        }
        else {
            $arguments = @("-std=c++20", "-fsyntax-only", "-I", $IncludeDir, $tempFile)
        }
        $output = & $Compiler @arguments 2>&1
        $exitCode = $LASTEXITCODE
        return [pscustomobject]@{ Code = $exitCode; Output = (($output | Out-String).Trim()) }
    }
    finally {
        Remove-Item -LiteralPath $tempFile -Force -ErrorAction SilentlyContinue
    }
}

$compiler = Find-CppCompiler
if ($null -eq $compiler) {
    if ($Strict) {
        Add-Failure "no C++ compiler found on PATH (clang++/g++/clang-cl/cl); -Strict requires one"
    }
    else {
        Write-Output "SKIP   header compile check: no C++ compiler on PATH (use -Strict to fail instead)"
    }
}
else {
    Write-Output "compiler: $compiler"
    $compileFailures = 0
    foreach ($header in $headers) {
        $relative = $header.FullName.Substring($includeRoot.Length + 1).Replace('\', '/')
        $result = Test-HeaderCompiles $compiler $includeRoot $relative
        if ($result.Code -ne 0) {
            Add-Failure "header does not compile standalone: $relative"
            $compileFailures++
            $lines = ($result.Output -split "`r?`n") | Select-Object -First 12
            foreach ($line in $lines) { Write-Output "       $line" }
        }
    }
    if ($compileFailures -eq 0) { Write-Check "all $($headers.Count) headers compile standalone" }
}

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
Write-Output ""
if ($script:Failures.Count -eq 0) {
    Write-Output "RESULT: PASS ($($script:Checks) check group(s))"
    exit 0
}
Write-Output "RESULT: FAIL ($($script:Failures.Count) problem(s))"
foreach ($failure in $script:Failures) {
    Write-Output "  - $failure"
}
exit 1