<#
.SYNOPSIS
    Installs the single OmniCodec.exe (ui\tools\publish-app.ps1) in Windows Sandbox, silently, in Installer then
    Portable mode, checks the result and uninstalls (docs/INSTALLER.md §10.1, CLAUDE.md §2 rule 6).

.DESCRIPTION
    Starts a disposable sandbox (networking off, exe read-only), runs guest-app-install.ps1 in the signed-in
    session (WinUI needs a desktop), waits for its result, stops the sandbox. Nothing is installed on this
    machine. Results go to <work>\builds\sandbox-results\app-<timestamp>.

.PARAMETER Exe
    Published exe. Default: <work>\builds\app\x64\OmniCodec.exe.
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
if (-not $Exe) { $Exe = Join-Path $work 'builds\app\x64\OmniCodec.exe' }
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
    <MappedFolder><HostFolder>$(ConvertTo-XmlText (Split-Path $Exe -Parent))</HostFolder><SandboxFolder>C:\OmniCodec\app</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $PSScriptRoot)</HostFolder><SandboxFolder>C:\OmniCodec\scripts</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $results)</HostFolder><SandboxFolder>C:\OmniCodec\results</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder>
  </MappedFolders>
  LOGON_COMMAND
</Configuration>
"@
$guest = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\OmniCodec\scripts\guest-app-install.ps1'
$done = Join-Path $results 'done'

if (-not $haveWsb) {
    # No wsb CLI (it comes with the Store version of Windows Sandbox): a .wsb file whose LogonCommand runs the
    # guest script in the sandbox's session. Only the sandbox processes started by this script are stopped.
    $wsbFile = Join-Path $results 'app-install.wsb'
    Set-Content $wsbFile ($config -replace 'LOGON_COMMAND', "<LogonCommand><Command>$(ConvertTo-XmlText $guest)</Command></LogonCommand>") -Encoding UTF8
    # A sandbox started while the previous one is still closing never runs its LogonCommand (seen twice on
    # 2026-12-12, runs started a minute after the last one): wait for the old client to go, then a short grace.
    $wait = (Get-Date).AddMinutes(3)
    while ((Get-Process -Name 'WindowsSandbox*' -ErrorAction SilentlyContinue) -and (Get-Date) -lt $wait) { Start-Sleep -Seconds 2 }
    Start-Sleep -Seconds 20
    $before = @(Get-Process -Name 'WindowsSandbox*' -ErrorAction SilentlyContinue | ForEach-Object Id)
    Write-Host 'starting Windows Sandbox (.wsb file)...'
    Start-Process $wsbFile | Out-Null
    try {
        $deadline = (Get-Date).AddSeconds($TimeoutSeconds + 240)
        while (-not (Test-Path $done) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 3 }
        if (-not (Test-Path $done)) { throw "guest script did not finish in time (see $results)" }
    }
    finally {
        if (-not $KeepOpen) {
            Get-Process -Name 'WindowsSandbox*' -ErrorAction SilentlyContinue | Where-Object { $_.Id -notin $before } |
                Stop-Process -Force -ErrorAction SilentlyContinue
        }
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
