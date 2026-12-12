<#
.SYNOPSIS
    Installs the single WICKit.exe (ui\tools\publish-app.ps1) in Windows Sandbox, silently, in Installer then
    Portable mode, checks the result and uninstalls (docs/INSTALLER.md §10.1, CLAUDE.md §2 rule 6).

.DESCRIPTION
    Starts a disposable sandbox (networking off, exe read-only), runs guest-app-install.ps1 in the signed-in
    session (WinUI needs a desktop), waits for its result, stops the sandbox. Nothing is installed on this
    machine. Results go to <work>\builds\sandbox-results\app-<timestamp>.

.PARAMETER Exe
    Published exe. Default: <work>\builds\app\x64\WICKit.exe.
.PARAMETER TimeoutSeconds
    Maximum wait for the guest script. Default: 900.
.PARAMETER KeepOpen
    Leave the sandbox running at the end.
#>
[CmdletBinding()]
param(
    [string]$Exe,
    [int]$TimeoutSeconds = 900,
    [switch]$KeepOpen,
    [switch]$UseWsbCli
)
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$work = Split-Path $Root -Parent
if (-not $Exe) { $Exe = Join-Path $work 'builds\app\x64\WICKit.exe' }
if (-not (Test-Path $Exe)) { throw "exe not found: $Exe (run ui\tools\publish-app.ps1 first)" }
# The guest needs a signed-in desktop (WinUI): a .wsb file with a LogonCommand gives one; `wsb start` does not
# (wsb exec -r ExistingLogin then finds no session). -UseWsbCli keeps the CLI route.
$haveWsb = $UseWsbCli -and [bool](Get-Command wsb -ErrorAction SilentlyContinue)
$sandboxExe = Join-Path $env:SystemRoot 'System32\WindowsSandbox.exe'
if (-not $haveWsb -and -not (Test-Path $sandboxExe)) { throw 'Windows Sandbox is not installed' }

$results = Join-Path $work "builds\sandbox-results\app-$(Get-Date -Format 'yyyyMMdd-HHmmss')"
New-Item -ItemType Directory -Force $results | Out-Null

function ConvertTo-XmlText([string]$Text) { [System.Security.SecurityElement]::Escape($Text) }
$config = @"
<Configuration>
  <Networking>Disable</Networking>
  <MappedFolders>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText (Split-Path $Exe -Parent))</HostFolder><SandboxFolder>C:\WICKit\app</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $PSScriptRoot)</HostFolder><SandboxFolder>C:\WICKit\scripts</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $results)</HostFolder><SandboxFolder>C:\WICKit\results</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder>
  </MappedFolders>
  LOGON_COMMAND
</Configuration>
"@
$guest = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\WICKit\scripts\guest-app-install.ps1'
$done = Join-Path $results 'done'

if (-not $haveWsb) {
    # A .wsb file whose LogonCommand runs the guest script in the sandbox's signed-in session (WinUI needs one).
    # The sandbox accepts one remote session at a time: a client killed with Stop-Process leaves that session
    # held for several minutes, and the next sandbox then shows "too many sessions established to that server",
    # never signs in and never runs its LogonCommand (seen on 2026-12-12). So: stop sandboxes with `wsb stop`
    # (the wsb CLI comes with the Store version of Windows Sandbox), never kill a client that is still connected,
    # and start again once if the guest has not started within 3 minutes.
    $wsbCli = [bool](Get-Command wsb -ErrorAction SilentlyContinue)
    function Get-SandboxIds { if ($wsbCli) { @((wsb list --raw | Out-String | ConvertFrom-Json).WindowsSandboxEnvironments | ForEach-Object { [string]$_.Id }) } else { @() } }
    $wsbFile = Join-Path $results 'app-install.wsb'
    $started = Join-Path $results 'started'
    $logon = "cmd.exe /c echo started > C:\WICKit\results\started & $guest"
    Set-Content $wsbFile ($config -replace 'LOGON_COMMAND', "<LogonCommand><Command>$(ConvertTo-XmlText $logon)</Command></LogonCommand>") -Encoding UTF8
    $wait = (Get-Date).AddMinutes(5)
    while ((@(Get-SandboxIds).Count -gt 0 -or (Get-Process -Name 'WindowsSandboxRemoteSession' -ErrorAction SilentlyContinue)) -and (Get-Date) -lt $wait) { Start-Sleep -Seconds 3 }
    if (@(Get-SandboxIds).Count -gt 0 -or (Get-Process -Name 'WindowsSandboxRemoteSession' -ErrorAction SilentlyContinue)) {
        throw 'another Windows Sandbox is still open: close it (or wait for it to end), then run this test again'
    }
    $before = @(Get-SandboxIds)
    $beforePids = @(Get-Process -Name 'WindowsSandbox*' -ErrorAction SilentlyContinue | ForEach-Object Id)
    function Stop-OurSandboxes {
        foreach ($id in @(Get-SandboxIds | Where-Object { $_ -notin $before })) { wsb stop --id $id *> $null }
        if (-not $wsbCli) {
            Get-Process -Name 'WindowsSandbox*' -ErrorAction SilentlyContinue | Where-Object { $_.Id -notin $beforePids } |
                Stop-Process -Force -ErrorAction SilentlyContinue
        }
        $gone = (Get-Date).AddSeconds(60)
        while ((Get-Process -Name 'WindowsSandboxRemoteSession' -ErrorAction SilentlyContinue) -and (Get-Date) -lt $gone) { Start-Sleep -Seconds 2 }
    }
    try {
        for ($attempt = 1; $attempt -le 2; $attempt++) {
            Write-Host "starting Windows Sandbox (.wsb file), attempt $attempt..."
            Start-Process $wsbFile | Out-Null
            $deadline = (Get-Date).AddMinutes(3)
            while (-not (Test-Path $started) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 3 }
            if (Test-Path $started) { break }
            Write-Host 'the guest script did not start (no signed-in session): stopping this sandbox'
            Stop-OurSandboxes
        }
        if (-not (Test-Path $started)) { throw "the sandbox never ran its logon command (see $results)" }
        $deadline = (Get-Date).AddSeconds($TimeoutSeconds + 240)
        while (-not (Test-Path $done) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 3 }
        if (-not (Test-Path $done)) { throw "guest script did not finish in time (see $results)" }
    }
    finally {
        if (-not $KeepOpen) { Stop-OurSandboxes }
    }
}
else {
$config = $config -replace 'LOGON_COMMAND', ''

Write-Host 'starting Windows Sandbox...'
$start = wsb start --config $config --raw | Out-String
$id = ($start | ConvertFrom-Json).Id
if (-not $id) { throw "wsb start failed: $start" }
Write-Host "sandbox $id"
try {
    $cmd = $guest
    $deadline = (Get-Date).AddMinutes(4)
    do {
        wsb exec --id $id -c $cmd -r ExistingLogin *> $null
        $launched = $LASTEXITCODE -eq 0
        if (-not $launched) { Start-Sleep -Seconds 5 }
    } until ($launched -or (Get-Date) -gt $deadline)
    if (-not $launched) { throw 'could not run the guest script in the sandbox' }

    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while (-not (Test-Path $done) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 3 }
    if (-not (Test-Path $done)) { throw "guest script did not finish within $TimeoutSeconds s (see $results)" }
}
finally {
    if (-not $KeepOpen) { wsb stop --id $id *> $null }
}
}
$result = Get-Content (Join-Path $results 'result.json') -Raw | ConvertFrom-Json
$result.checks | Where-Object { -not $_.ok } | ForEach-Object { Write-Host "FAILED: $($_.name) $($_.detail)" }
Write-Host "$(@($result.checks).Count - $result.failed)/$(@($result.checks).Count) checks passed - $results"
if (-not $result.ok) { exit 1 }
