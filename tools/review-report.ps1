# Review report gate for xxhh_edi (t24).
# Verifies docs/review.md findings each cite an existing repository file and an
# in-range line, that severity totals and the verdict are self-consistent, and
# that the frozen contract is still 23 commands / 28 permissions without /tp.
$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$reportPath = Join-Path $repo 'docs/review.md'
$contractPath = Join-Path $repo 'include/edi/core/contract.h'

$checks = 0
$fails = 0
function Add-Check([string]$name, [bool]$ok, [string]$detail) {
    $script:checks++
    if ($ok) {
        Write-Host ("[PASS] " + $name)
    }
    else {
        $script:fails++
        Write-Host ("[FAIL] " + $name)
        if ($detail.Length -gt 0) {
            Write-Host ("       " + $detail)
        }
    }
}

Write-Host "[review-report] validating docs/review.md and contract.h"

$reportExists = Test-Path -LiteralPath $reportPath
Add-Check 'review.md exists' $reportExists $reportPath
if (-not $reportExists) { exit 1 }

$text = [System.IO.File]::ReadAllText($reportPath)

# --- verdict line ---------------------------------------------------------
$verdict = ''
$verdictMatch = [regex]::Match($text, '(?m)^verdict:\s*([A-Za-z_]+)')
if ($verdictMatch.Success) { $verdict = $verdictMatch.Groups[1].Value.ToLowerInvariant() }
Add-Check 'verdict line present (pass|needs_revision|reject)' `
    ($verdict -eq 'pass' -or $verdict -eq 'needs_revision' -or $verdict -eq 'reject') `
    ("found: '" + $verdict + "'")

# --- findings: each bullet must cite an existing file and in-range line ----
$pattern = '(?m)^- \*\*(P[012])-(\d+)\*\* `([^`\r\n]+):(\d+)`'
$matches = [regex]::Matches($text, $pattern)
$count0 = 0
$count1 = 0
$count2 = 0
$badPaths = @()
$badLines = @()
foreach ($m in $matches) {
    $severity = $m.Groups[1].Value
    $rel = $m.Groups[3].Value
    $line = [int]$m.Groups[4].Value
    if ($severity -eq 'P0') { $count0++ }
    if ($severity -eq 'P1') { $count1++ }
    if ($severity -eq 'P2') { $count2++ }

    $full = Join-Path $repo $rel
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
        $badPaths += $rel
        continue
    }
    $resolved = [System.IO.Path]::GetFullPath($full)
    if (-not $resolved.StartsWith($repo, [System.StringComparison]::OrdinalIgnoreCase)) {
        $badPaths += $rel
        continue
    }
    $lineCount = [System.IO.File]::ReadAllLines($full).Length
    if ($line -lt 1 -or $line -gt $lineCount) {
        $badLines += ($rel + ':' + $line + ' (file has ' + $lineCount + ' lines)')
    }
}

Add-Check 'at least one finding bullet with file:line' ($matches.Count -gt 0) 'no finding matched - **P?-n** `path:line`'
Add-Check ('all ' + $matches.Count + ' finding path(s) exist') ($badPaths.Count -eq 0) ($badPaths -join ', ')
Add-Check ('all ' + $matches.Count + ' finding line(s) in range') ($badLines.Count -eq 0) ($badLines -join '; ')

$total = $count0 + $count1 + $count2
Add-Check 'severity totals agree with bullet counts' ($total -eq $matches.Count) ($total.ToString() + ' vs ' + $matches.Count)

$declared = ''
$totalsMatch = [regex]::Match($text, '(?m)^Findings:\s*P0=(\d+)\s+P1=(\d+)\s+P2=(\d+)')
if ($totalsMatch.Success) {
    $declared = 'P0=' + $totalsMatch.Groups[1].Value + ' P1=' + $totalsMatch.Groups[2].Value +
                ' P2=' + $totalsMatch.Groups[3].Value
}
$actual = 'P0=' + $count0 + ' P1=' + $count1 + ' P2=' + $count2
Add-Check 'Findings totals line matches actual bullets' ($declared -eq $actual) ('declared: ' + $declared + '; actual: ' + $actual)

$blocking = $count0 + $count1
if ($blocking -gt 0) {
    Add-Check 'verdict fails when P0/P1 findings exist' `
        ($verdict -eq 'needs_revision' -or $verdict -eq 'reject') `
        ('verdict=' + $verdict + ' but P0+P1=' + $blocking)
}
else {
    Add-Check 'verdict passes when no P0/P1 findings exist' ($verdict -eq 'pass') ('verdict=' + $verdict)
}

Add-Check 'report states P0/P1 severities and per-finding files' `
    ($count0 + $count1 + $count2 -gt 0) 'empty finding list'

# --- frozen contract: 23 commands / 28 permissions, no /tp ----------------
$contractExists = Test-Path -LiteralPath $contractPath
Add-Check 'contract.h exists' $contractExists $contractPath
if ($contractExists) {
    $contract = [System.IO.File]::ReadAllText($contractPath)

    $has23 = [regex]::IsMatch($contract, 'sizeof\(kCommands\)[^;]*==\s*23')
    $has28 = [regex]::IsMatch($contract, 'sizeof\(kPermissions\)[^;]*==\s*28')
    Add-Check 'contract.h static_assert kCommands == 23' $has23 'expected sizeof(kCommands) ... == 23'
    Add-Check 'contract.h static_assert kPermissions == 28' $has28 'expected sizeof(kPermissions) ... == 28'

    $commandCount = [regex]::Matches($contract, '(?m)^\s*CommandSpec\{').Count
    $permissionCount = [regex]::Matches($contract, '(?m)^\s*PermissionSpec\{').Count
    Add-Check 'contract.h declares exactly 23 CommandSpec entries' ($commandCount -eq 23) ('found ' + $commandCount)
    Add-Check 'contract.h declares exactly 28 PermissionSpec entries' ($permissionCount -eq 28) ('found ' + $permissionCount)

    $tpCommand = [regex]::IsMatch($contract, '\.name\s*=\s*"tp"\s*,')
    $tpPermission = [regex]::IsMatch($contract, '"xxhh_edi\.command\.tp"')
    Add-Check 'contract.h has no obsolete /tp command spec' (-not $tpCommand) 'name = "tp" is still declared'
    Add-Check 'contract.h has no obsolete xxhh_edi.command.tp permission' (-not $tpPermission) 'node is still declared'
}

Add-Check 'report records kCommands == 23' ([regex]::IsMatch($text, 'kCommands\s*==\s*23')) 'contract summary missing'
Add-Check 'report records kPermissions == 28' ([regex]::IsMatch($text, 'kPermissions\s*==\s*28')) 'contract summary missing'

if ($fails -eq 0) {
    Write-Host ("RESULT: PASS (" + $checks + " check group(s))")
    exit 0
}
Write-Host ("RESULT: FAILED (" + $fails + " of " + $checks + " check group(s))")
exit 1