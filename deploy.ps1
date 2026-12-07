#requires -Version 5.1
<#
.SYNOPSIS
    Deploy the built xxhh_edi plugin to the Endstone VPS and verify the log.

.DESCRIPTION
    Flow:
      1. build.ps1 (Release, default unless -SkipBuild)
      2. scp the dll to a staged path inside the remote plugins folder
      3. stop the scheduled task Endstone-1.26.52 and wait for endstone.exe /
         bedrock_server.exe to exit (force after -StopTimeoutSec)
      4. atomically swap the staged dll into endstone_xxhh_edi.dll
      5. start the scheduled task again (interactive session)
      6. poll <RemoteLog> for the xxhh_edi plugin load line and print the tail

    -DryRun prints every command (build, scp, stop/start scripts, log poll)
    without touching the VPS.

.PARAMETER DryRun
    Print the complete deployment plan and exit 0.

.EXAMPLE
    pwsh -File xxhh-edi/deploy.ps1 -DryRun
    pwsh -File xxhh-edi/deploy.ps1
#>
[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$DllPath = '',
    [string]$HostName = '202.189.15.98',
    [int]$Port = 66,
    [string]$User = 'administrator',
    [string]$SshKey = '',
    [string]$RemoteDir = 'C:\Endstone12652\server\bedrock_server\plugins',
    [string]$TaskName = 'Endstone-1.26.52',
    [string]$RemoteLog = 'C:\Endstone12652\server\bedrock_server\logs\latest.log',
    [int]$StopTimeoutSec = 40,
    [int]$LogTimeoutSec = 90,
    [int]$LogTail = 60,
    [switch]$DryRun,
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

function Fail([string]$message, [int]$code) {
    Write-Host "[deploy] ERROR: $message" -ForegroundColor Red
    exit $code
}

function Step([string]$message) {
    Write-Host "[deploy] $message" -ForegroundColor Cyan
}

if ([string]::IsNullOrWhiteSpace($Root)) {
    $Root = $PSScriptRoot
}
if (-not (Test-Path -LiteralPath $Root)) {
    Fail "repository root not found: $Root" 2
}
$Root = (Resolve-Path -LiteralPath $Root).Path
$workspace = Split-Path -Parent $Root

if ([string]::IsNullOrWhiteSpace($DllPath)) {
    $DllPath = Join-Path $Root 'build\Release\endstone_xxhh_edi.dll'
}
if ([string]::IsNullOrWhiteSpace($SshKey)) {
    $SshKey = Join-Path $workspace '.ssh\mru0key'
}

$sshExe = 'C:\Windows\System32\OpenSSH\ssh.exe'
$scpExe = 'C:\Windows\System32\OpenSSH\scp.exe'
if (-not (Test-Path -LiteralPath $sshExe)) {
    $cmd = Get-Command ssh.exe -ErrorAction SilentlyContinue
    if ($cmd) { $sshExe = $cmd.Source } else { Fail 'ssh.exe not found' 2 }
}
if (-not (Test-Path -LiteralPath $scpExe)) {
    $cmd = Get-Command scp.exe -ErrorAction SilentlyContinue
    if ($cmd) { $scpExe = $cmd.Source } else { Fail 'scp.exe not found' 2 }
}

$RemoteDll = ($RemoteDir.TrimEnd('\') + '\endstone_xxhh_edi.dll')
$RemoteStage = $RemoteDll + '.staged'
$RemoteDirPosix = $RemoteDir.Replace('\', '/')
$RemoteStagePosix = $RemoteStage.Replace('\', '/')
$Target = "$User@$HostName"
$SshOptions = @('-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15', '-o', 'StrictHostKeyChecking=accept-new')

function Invoke-RemoteScript {
    param([string]$Script)
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($Script))
    $remoteCommand = "powershell -NoProfile -EncodedCommand $encoded"
    $output = & $sshExe -i $SshKey -p $Port @SshOptions $Target $remoteCommand 2>&1
    return [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = @($output) }
}

# Remote scripts (single-quoted here-strings keep the remote PowerShell variables intact).
$StopScriptTemplate = @'
$task = '__TASK__'
$stage = '__STAGE__'
$final = '__FINAL__'
$timeoutSec = __TIMEOUT__
try {
    Stop-ScheduledTask -TaskName $task -ErrorAction Stop
    Write-Output 'STOP=ok'
}
catch {
    Write-Output ('STOP=skip:' + $_.Exception.Message)
}
$deadline = (Get-Date).AddSeconds($timeoutSec)
do {
    $procs = Get-Process -Name endstone,bedrock_server -ErrorAction SilentlyContinue
    if (-not $procs) { break }
    Start-Sleep -Milliseconds 500
} while ((Get-Date) -lt $deadline)
$procs = Get-Process -Name endstone,bedrock_server -ErrorAction SilentlyContinue
if ($procs) {
    Write-Output ('FORCE=' + (($procs | ForEach-Object { $_.Name }) -join ','))
    $procs | Stop-Process -Force
    Start-Sleep -Seconds 2
}
$procs = Get-Process -Name endstone,bedrock_server -ErrorAction SilentlyContinue
Write-Output ('PROCS=' + (($procs | ForEach-Object { $_.Name }) -join ','))
if (-not (Test-Path -LiteralPath $stage)) {
    Write-Output 'STAGE=missing'
    exit 3
}
if ($procs) {
    Write-Output 'PROCS=alive'
    exit 4
}
try {
    if (Test-Path -LiteralPath $final) { Remove-Item -LiteralPath $final -Force -ErrorAction Stop }
    Move-Item -LiteralPath $stage -Destination $final -Force -ErrorAction Stop
    Write-Output 'SWAP=ok'
}
catch {
    Write-Output ('SWAP=error:' + $_.Exception.Message)
    exit 5
}
$item = Get-Item -LiteralPath $final
Write-Output ('SIZE=' + $item.Length)
Write-Output ('HASH=' + (Get-FileHash -LiteralPath $final -Algorithm SHA256).Hash)
'@
$StopScript = $StopScriptTemplate.Replace('__TASK__', $TaskName).Replace('__STAGE__', $RemoteStage).Replace('__FINAL__', $RemoteDll).Replace('__TIMEOUT__', [string]$StopTimeoutSec)

$StartScriptTemplate = @'
$task = '__TASK__'
try {
    Start-ScheduledTask -TaskName $task -ErrorAction Stop
    Write-Output 'START=ok'
}
catch {
    Write-Output ('START=error:' + $_.Exception.Message)
    schtasks.exe /Run /TN $task | Out-Null
    Write-Output ('SCHTASKS=' + $LASTEXITCODE)
}
Start-Sleep -Seconds 2
Write-Output ('STATE=' + (Get-ScheduledTask -TaskName $task).State)
'@
$StartScript = $StartScriptTemplate.Replace('__TASK__', $TaskName)

$LogPollScript = "`$p='" + $RemoteLog + "'; if (Test-Path -LiteralPath `$p) { `$i=Get-Item -LiteralPath `$p; Write-Output ('MTIME=' + `$i.LastWriteTimeUtc.Ticks); Get-Content -LiteralPath `$p -Tail 200 } else { 'LOG_MISSING' }"
$LogStampScript = "`$p='" + $RemoteLog + "'; if (Test-Path -LiteralPath `$p) { (Get-Item -LiteralPath `$p).LastWriteTimeUtc.Ticks } else { '0' }"

if ($DryRun) {
    Write-Host ''
    Write-Host 'xxhh_edi deployment plan (dry run)' -ForegroundColor Cyan
    Write-Host ''
    Write-Host '  1) Build Release plugin'
    if ($SkipBuild) {
        Write-Host '     skipped (-SkipBuild)'
    }
    else {
        Write-Host ("     powershell -NoProfile -ExecutionPolicy Bypass -File `"{0}`" -Root `"{1}`"" -f (Join-Path $Root 'build.ps1'), $Root)
    }
    Write-Host ''
    Write-Host '  2) Stage the dll with scp'
    Write-Host ("     scp -i `"{0}`" -P {1} -o BatchMode=yes -o StrictHostKeyChecking=accept-new `"{2}`" `"{3}:{4}`"" -f $SshKey, $Port, $DllPath, $Target, $RemoteStagePosix)
    Write-Host ''
    Write-Host '  3) Stop Endstone, wait for exit, swap the dll (remote PowerShell)'
    $StopScript -split "`r?`n" | ForEach-Object { Write-Host ("     " + $_) }
    Write-Host ''
    Write-Host '  4) Start the scheduled task (interactive session)'
    $StartScript -split "`r?`n" | ForEach-Object { Write-Host ("     " + $_) }
    Write-Host ''
    Write-Host '  5) Poll the server log for the plugin load line'
    Write-Host ("     ssh -i `"{0}`" -p {1} {2} `"Get-Content -LiteralPath '{3}' -Tail 200`"" -f $SshKey, $Port, $Target, $RemoteLog)
    Write-Host ("     wait up to {0}s for: Enabling xxhh_edi | xxhh_edi enabled | Loading xxhh_edi" -f $LogTimeoutSec)
    Write-Host ''
    Write-Host '  6) Print the last log lines'
    Write-Host ("     ssh -i `"{0}`" -p {1} {2} ... Get-Content -Tail {3} `"{4}`"" -f $SshKey, $Port, $Target, $LogTail, $RemoteLog)
    Write-Host ''
    Write-Host '[deploy] DRY RUN complete (nothing was changed)' -ForegroundColor Green
    exit 0
}

if (-not (Test-Path -LiteralPath $SshKey)) {
    Fail "ssh key not found: $SshKey" 2
}
if (-not $SkipBuild) {
    Step '1/6 building Release plugin'
    $buildScript = Join-Path $Root 'build.ps1'
    & (Join-Path $PSHOME 'powershell.exe') -NoProfile -ExecutionPolicy Bypass -File $buildScript -Root $Root
    if ($LASTEXITCODE -ne 0) {
        Fail "build failed (exit $LASTEXITCODE)" 1
    }
}
if (-not (Test-Path -LiteralPath $DllPath)) {
    Fail "plugin dll not found: $DllPath" 1
}
$localHash = (Get-FileHash -LiteralPath $DllPath -Algorithm SHA256).Hash
Step "local dll: $DllPath ($((Get-Item -LiteralPath $DllPath).Length) bytes, SHA256 $localHash)"

Step '2/6 ensuring remote plugins folder and staging the dll'
$mkdirScript = "New-Item -ItemType Directory -Force -Path '" + $RemoteDir + "' | Out-Null; Write-Output 'MKDIR=ok'"
$mkdir = Invoke-RemoteScript $mkdirScript
if ($mkdir.ExitCode -ne 0) { Fail ("remote mkdir failed: " + ($mkdir.Output -join ' ')) 3 }

& $scpExe -i $SshKey -P $Port @SshOptions $DllPath ($Target + ':' + $RemoteStagePosix)
if ($LASTEXITCODE -ne 0) {
    Fail "scp failed (exit $LASTEXITCODE)" 3
}
$stagedHashScript = "`$p='" + $RemoteStage + "'; if (Test-Path -LiteralPath `$p) { Write-Output ('SIZE=' + (Get-Item -LiteralPath `$p).Length); Write-Output ('HASH=' + (Get-FileHash -LiteralPath `$p -Algorithm SHA256).Hash) } else { 'MISSING' }"
$staged = Invoke-RemoteScript $stagedHashScript
$stagedText = $staged.Output -join "`n"
if ($stagedText -notmatch 'HASH=([0-9A-F]+)') {
    Fail ("staged dll verification failed: " + $stagedText) 3
}
$remoteStagedHash = $Matches[1]
if ($remoteStagedHash -ne $localHash) {
    Fail "staged hash mismatch: local $localHash remote $remoteStagedHash" 3
}
Step 'staged copy verified (SHA256 match)'

Step '3/6 stopping Endstone and swapping the dll'
$stop = Invoke-RemoteScript $StopScript
$stopText = $stop.Output -join "`n"
$stop.Output | ForEach-Object { Write-Host ("    " + $_) }
if ($stopText -match 'SWAP=error' -or $stop.ExitCode -ne 0) {
    Write-Host '[deploy] swap failed; attempting to start the server again' -ForegroundColor Yellow
    $restart = Invoke-RemoteScript $StartScript
    $restart.Output | ForEach-Object { Write-Host ("    " + $_) }
    Fail "dll swap failed (exit $($stop.ExitCode))" 4
}
if ($stopText -match 'HASH=([0-9A-F]+)') {
    if ($Matches[1] -ne $localHash) {
        Fail "deployed hash mismatch: expected $localHash got $($Matches[1])" 4
    }
}

Step '4/6 starting Endstone'
# Remember the log timestamp before the restart so only fresh lines can satisfy
# the verification below.
$preStamp = Invoke-RemoteScript $LogStampScript
$preTicks = [int64]0
if ($preStamp.Output.Count -gt 0 -and [int64]::TryParse([string]$preStamp.Output[0], [ref]$preTicks) -eq $false) {
    $preTicks = 0
}
$start = Invoke-RemoteScript $StartScript
$startText = $start.Output -join "`n"
$start.Output | ForEach-Object { Write-Host ("    " + $_) }
if ($start.ExitCode -ne 0 -or $startText -match 'START=error') {
    Step 'Start-ScheduledTask failed; check the interactive Administrator session'
}
if ($startText -notmatch 'STATE=(Running|Ready)') {
    Fail "server task did not reach a running state: $startText" 5
}

Step "5/6 waiting up to ${LogTimeoutSec}s for the plugin load line in $RemoteLog"
$deadline = (Get-Date).AddSeconds($LogTimeoutSec)
$matched = @()
$logLines = @()
$loadFailure = @()
while ((Get-Date) -lt $deadline) {
    $poll = Invoke-RemoteScript $LogPollScript
    $logLines = @($poll.Output | ForEach-Object { [string]$_ })
    $postTicks = [int64]0
    if ($logLines.Count -gt 0 -and $logLines[0] -match '^MTIME=(\d+)$') {
        $postTicks = [int64]$Matches[1]
        $logLines = @($logLines | Select-Object -Skip 1)
    }
    if ($postTicks -gt $preTicks) {
        $matched = @($logLines | Where-Object { $_ -match 'Enabling xxhh_edi|xxhh_edi enabled|Loading xxhh_edi' })
        $loadFailure = @($logLines | Where-Object { $_ -match 'Failed to load c\+\+ plugin|incompatible API version' })
    }
    if ($matched.Count -gt 0) { break }
    if ($loadFailure.Count -gt 0) { break }
    Start-Sleep -Seconds 3
}
if ($loadFailure.Count -gt 0) {
    $loadFailure | ForEach-Object { Write-Host ("    " + $_) -ForegroundColor Red }
    Fail 'the server reported a plugin load failure' 6
}
if ($matched.Count -eq 0) {
    Write-Host '[deploy] last log lines:' -ForegroundColor Yellow
    $logLines | Select-Object -Last $LogTail | ForEach-Object { Write-Host ("    " + $_) }
    Fail "plugin load line not found within ${LogTimeoutSec}s" 6
}

Step '6/6 plugin load line(s) observed'
$matched | ForEach-Object { Write-Host ("    " + $_) -ForegroundColor Green }
Write-Host ''
Write-Host '[deploy] last log lines:' -ForegroundColor DarkGray
$logLines | Select-Object -Last $LogTail | ForEach-Object { Write-Host ("    " + $_) }

Write-Host ''
Write-Host '[deploy] PASS xxhh_edi deployed and loaded' -ForegroundColor Green
Write-Host "  remote : $RemoteDll"
Write-Host "  task   : $TaskName"
Write-Host "  log    : $RemoteLog"
exit 0