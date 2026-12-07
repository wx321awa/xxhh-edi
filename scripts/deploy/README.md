# Deployment assets

`deploy.ps1` (repository root) is the single entry point:

```powershell
pwsh -File xxhh-edi/deploy.ps1 -DryRun   # print every command, change nothing
pwsh -File xxhh-edi/deploy.ps1           # build, stage, stop, swap, start, verify log
```

## Remote contract

| Item | Value |
|---|---|
| Host | `202.189.15.98:66`, user `administrator` |
| SSH key | `<workspace>/.ssh/mru0key` |
| Plugins dir | `C:\Endstone12652\server\bedrock_server\plugins` |
| Scheduled task | `Endstone-1.26.52` (interactive session required) |
| Server log | `C:\Endstone12652\server\bedrock_server\logs\latest.log` |

The dll is first copied to `endstone_xxhh_edi.dll.staged`, verified by SHA-256,
then swapped into place after `endstone.exe` / `bedrock_server.exe` have exited.
If the swap fails the task is started again before the script reports failure.

## Manual fallback

If PowerShell remoting/ssh is unavailable, the same steps can be executed on the
VPS console:

```powershell
Stop-ScheduledTask -TaskName 'Endstone-1.26.52'
Get-Process endstone,bedrock_server -ErrorAction SilentlyContinue | Stop-Process -Force
Move-Item -Force 'plugins\endstone_xxhh_edi.dll.staged' 'plugins\endstone_xxhh_edi.dll'
Start-ScheduledTask -TaskName 'Endstone-1.26.52'
Get-Content 'C:\Endstone12652\server\bedrock_server\logs\latest.log' -Tail 60
```