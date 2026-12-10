<#
.SYNOPSIS
    Real registration test of the legacy, web, heif, raw, pro, layers and vector modules in Windows Sandbox (CLAUDE.md §2 rule 6).

.DESCRIPTION
    Starts a disposable sandbox (networking off, package read-only), runs
    guest-registration-test.ps1 inside it as System, waits for its result, stops the sandbox.
    Nothing is registered on this machine. Requires Windows Sandbox and its `wsb` command
    (Windows 11 24H2+).

    Results (log, PNG decoded through WIC, registry snapshots, result.json) go to
    <BuildRoot>\sandbox-results\<timestamp>.

.PARAMETER BuildRoot
    Folder given to tools\build.ps1 -BuildRoot. Default: <repo>\out.
.PARAMETER Preset
    Package to test (<BuildRoot>\<Preset>\package). Default: minimal (Release).
.PARAMETER TimeoutSeconds
    Maximum wait for the guest script. Default: 600.
.PARAMETER KeepOpen
    Leave the sandbox running at the end.
.PARAMETER KeepInstalled
    Skip the uninstall phase and leave the sandbox open with the codecs installed, for the
    manual Explorer check of docs/MANUAL_TESTS.md (samples in C:\OmniCodec\input\samples).
#>
[CmdletBinding()]
param(
    [string]$BuildRoot,
    [string]$Preset = 'minimal',
    [int]$TimeoutSeconds = 600,
    [switch]$KeepOpen,
    [switch]$KeepInstalled
)
if ($KeepInstalled) { $KeepOpen = $true }

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $BuildRoot) { $BuildRoot = Join-Path $Root 'out' }
$package = Join-Path $BuildRoot "$Preset\package"
$build = Join-Path $BuildRoot "build\$Preset"
if (-not (Test-Path (Join-Path $package 'tools\omnicodec.exe'))) {
    throw "Package not found: $package (run tools\build.ps1 -Preset $Preset first)"
}
if (-not (Get-Command wsb -ErrorAction SilentlyContinue)) { throw 'wsb (Windows Sandbox CLI) not found' }

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$results = Join-Path $BuildRoot "sandbox-results\$stamp"
$inputDir = Join-Path $BuildRoot "sandbox-input\$stamp"
New-Item -ItemType Directory -Force $results, (Join-Path $inputDir 'samples') | Out-Null

# Samples: the valid files of the e2e tests (those for which a reference PNG was written).
$work = @('modules\legacy\pnm_work', 'modules\legacy\formats_work') | ForEach-Object { Join-Path $build $_ }
$samples = @(foreach ($w in $work) {
    Get-ChildItem $w -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -ne '.png' -and (Test-Path "$($_.FullName).png") }
})
# pro, layers, vector: valid samples are those for which the e2e test wrote <name>.png in e2e_work.
foreach ($m in 'pro', 'layers', 'vector') {
    $e2e = Join-Path $build "modules\$m\e2e_work"
    $samples += @(Get-ChildItem (Join-Path $e2e 'samples') -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Extension -notin '.json', '.png' -and (Test-Path (Join-Path $e2e "$($_.Name).png")) })
}
if (-not $samples) { throw "No sample in $($work -join ', '): run the tests of preset $Preset first" }
$samples | Copy-Item -Destination (Join-Path $inputDir 'samples')

# img_web / img_heif samples (written by make_web_samples / make_heif_samples during the e2e
# tests), in their own folder: the guest checks which decoder Windows picks for them (Windows 11
# has its own WebP and JPEG XL, and AVIF with the AV1 extension of the Store).
foreach ($m in 'web', 'heif') {
    $dirSamples = Join-Path $build "modules\$m\e2e_work\samples"
    if (Test-Path $dirSamples) {
        New-Item -ItemType Directory -Force (Join-Path $inputDir 'web') | Out-Null
        Get-ChildItem $dirSamples -File | Where-Object { $_.Extension -in '.webp', '.jxl', '.flif', '.avif', '.heic' } |
            Copy-Item -Destination (Join-Path $inputDir 'web')
    }
}

# img_raw: real camera files of the corpus (tests/corpus/fetch_raw.ps1) that raw.e2e decoded
# (<name>.png in e2e_work). Windows may already decode some (DNG, Microsoft Raw extension): they go
# with the web/heif samples, whose default selection is checked against the decoder Windows had.
$rawCorpus = $null
$probe = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
for ($i = 0; $i -lt 4 -and $probe; $i++) {
    if (Test-Path (Join-Path $probe 'donnees')) { $rawCorpus = Join-Path $probe 'donnees\corpus\raw'; break }
    $probe = Split-Path $probe -Parent
}
if (-not $rawCorpus) { $rawCorpus = Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'out\work\donnees\corpus\raw' }
$rawWork = Join-Path $build 'modules\raw\e2e_work'
if ((Test-Path $rawCorpus) -and (Test-Path $rawWork)) {
    New-Item -ItemType Directory -Force (Join-Path $inputDir 'web') | Out-Null
    Get-ChildItem $rawCorpus -File | Where-Object { Test-Path (Join-Path $rawWork "$($_.Name).png") } |
        Copy-Item -Destination (Join-Path $inputDir 'web')
}

# Extensions and CLSIDs of the tested modules (implemented formats only), from formats.toml.
$py = @'
import json, sys, tomllib
data = tomllib.load(open(sys.argv[1], "rb"))
fmts = [f for f in data["format"] if f["module"] in ("legacy", "web", "heif", "raw", "pro", "layers", "vector") and f.get("implemented", True)]
print(json.dumps({"extensions": sorted({e for f in fmts for e in f["extensions"]}),
                  "clsids": [f["clsid"] for f in fmts],
                  "replace": sorted({e for f in fmts if f.get("replace_windows") for e in f["extensions"]})}))
'@
$targets = $py | python -I - (Join-Path $Root 'formats.toml')
if ($LASTEXITCODE -ne 0) { throw 'cannot read formats.toml' }
Set-Content (Join-Path $inputDir 'targets.json') $targets -Encoding UTF8

function ConvertTo-XmlText([string]$Text) { [System.Security.SecurityElement]::Escape($Text) }
$config = @"
<Configuration>
  <Networking>Disable</Networking>
  <MappedFolders>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $package)</HostFolder><SandboxFolder>C:\OmniCodec\package</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $inputDir)</HostFolder><SandboxFolder>C:\OmniCodec\input</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $PSScriptRoot)</HostFolder><SandboxFolder>C:\OmniCodec\scripts</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$(ConvertTo-XmlText $results)</HostFolder><SandboxFolder>C:\OmniCodec\results</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder>
  </MappedFolders>
</Configuration>
"@

Write-Host "starting Windows Sandbox..."
$start = wsb start --config $config --raw | Out-String
$id = ($start | ConvertFrom-Json).Id
if (-not $id) { throw "wsb start failed: $start" }
Write-Host "sandbox $id"
try {
    # The sandbox accepts commands once booted: retry the launch for up to 3 minutes.
    $cmd = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\OmniCodec\scripts\guest-registration-test.ps1' + $(if ($KeepInstalled) { ' -KeepInstalled' } else { '' })
    $deadline = (Get-Date).AddMinutes(3)
    do {
        wsb exec --id $id -c $cmd -r System *> $null
        $launched = $LASTEXITCODE -eq 0
        if (-not $launched) { Start-Sleep -Seconds 5 }
    } until ($launched -or (Get-Date) -gt $deadline)
    if (-not $launched) { throw 'could not run the guest script in the sandbox' }

    $done = Join-Path $results 'done'
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while (-not (Test-Path $done) -and (Get-Date) -lt $deadline) { Start-Sleep -Seconds 3 }
    if (-not (Test-Path $done)) { throw "guest script did not finish within $TimeoutSeconds s (see $results)" }
}
finally {
    if (-not $KeepOpen) { wsb stop --id $id *> $null }
}

$result = Get-Content (Join-Path $results 'result.json') -Raw | ConvertFrom-Json
foreach ($c in $result.checks) {
    $color = if ($c.ok) { 'Green' } else { 'Red' }
    Write-Host ("{0} {1} {2}" -f ($(if ($c.ok) { 'OK  ' } else { 'FAIL' }), $c.name, $c.detail)) -ForegroundColor $color
}
Write-Host "results: $results"
if ($result.failed -gt 0) { exit 1 }
