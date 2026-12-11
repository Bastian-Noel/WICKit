<#
.SYNOPSIS
    Real registration test (runtime in Program Files, Settings > Apps entry, uninstall --all, clear-cache) of the legacy, web, heif, raw, pro, layers and vector modules in Windows Sandbox (CLAUDE.md §2 rule 6).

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

$userResults = @{}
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

    # In the user's session (the guest script runs as System, whose profile and thumbnail cache are not
    # the user's): clear-cache, then clear-cache --restart-explorer, then, informative only, whether a
    # non-elevated `install` reports elevation_required.
    $cli = 'C:\OmniCodec\package\tools\omnicodec.exe'
    $userRuns = @(
        @{ name = 'clear-cache'; args = 'clear-cache' },
        @{ name = 'clear-cache-restart'; args = 'clear-cache --restart-explorer' }
    )
    if (-not $KeepInstalled) { $userRuns += @{ name = 'install-user'; args = 'install --modules legacy' } }
    foreach ($u in $userRuns) {
        $outFile = "C:\OmniCodec\results\$($u.name).json"
        wsb exec --id $id -c "cmd.exe /c $cli $($u.args) --json > $outFile 2> C:\OmniCodec\results\$($u.name).err" -r ExistingLogin *> $null
        $hostFile = Join-Path $results "$($u.name).json"
        $deadline = (Get-Date).AddSeconds(90)
        $doc = $null
        while (-not $doc -and (Get-Date) -lt $deadline) {
            Start-Sleep -Seconds 2
            try { $doc = Get-Content $hostFile -Raw -ErrorAction Stop | ConvertFrom-Json -ErrorAction Stop } catch { $doc = $null }
        }
        $userResults[$u.name] = $doc
    }
}
finally {
    if (-not $KeepOpen) { wsb stop --id $id *> $null }
}

$result = Get-Content (Join-Path $results 'result.json') -Raw | ConvertFrom-Json
foreach ($c in $result.checks) {
    $color = if ($c.ok) { 'Green' } else { 'Red' }
    Write-Host ("{0} {1} {2}" -f ($(if ($c.ok) { 'OK  ' } else { 'FAIL' }), $c.name, $c.detail)) -ForegroundColor $color
}
# User-session checks (clear-cache must work; the elevation probe is informative).
$userFailed = 0
function Write-UserCheck([string]$Name, [bool]$Ok, [string]$Detail) {
    Write-Host ("{0} {1} {2}" -f ($(if ($Ok) { 'OK  ' } else { 'FAIL' }), $Name, $Detail)) -ForegroundColor $(if ($Ok) { 'Green' } else { 'Red' })
    if (-not $Ok) { $script:userFailed++ }
}
$cc = $userResults['clear-cache']
Write-UserCheck 'clear-cache --json parses (user session)' ($null -ne $cc) ''
if ($cc) {
    Write-UserCheck 'clear-cache ok' ($cc.ok -eq $true) $cc.message
    Write-UserCheck 'clear-cache ran the Disk Cleanup handler' ($cc.handler.run -eq $true) "clsid $($cc.handler.clsid) result $($cc.handler.result) space $($cc.handler.space_bytes)"
    Write-Host "      deleted: $(@($cc.deleted) -join ', ') / locked: $(@($cc.locked) -join ', ')"
}
$ccr = $userResults['clear-cache-restart']
Write-UserCheck 'clear-cache --restart-explorer --json parses' ($null -ne $ccr) ''
if ($ccr) {
    Write-UserCheck 'clear-cache --restart-explorer leaves no locked file' ($ccr.ok -eq $true -and @($ccr.locked).Count -eq 0) "$($ccr.message) restarted=$($ccr.explorer_restarted)"
}
$iu = $userResults['install-user']
if ($iu) { Write-Host "INFO non-elevated install in the user session: ok=$($iu.ok) error=$($iu.error) ($($iu.message))" }
Write-Host "results: $results"
if ($result.failed -gt 0 -or $userFailed -gt 0) { exit 1 }
