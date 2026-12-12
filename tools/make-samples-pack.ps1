<#
.SYNOPSIS
    Builds exemples-<version>.zip: one valid file per implemented image extension, for the app's Preview page.

.DESCRIPTION
    Samples come from the e2e outputs of a build tree (a sample is valid when the test wrote <name>.png or
    <name>.<n>.png next to it) and, for RAW, from the CC0 camera files of the corpus (licence read from its
    sources.json: a file whose licence does not allow redistribution is left out and reported).
    Extensions with no sample of their own reuse a valid file of the same format (same bytes, other extension)
    and are marked "alias" in manifest.json. No video. Writes <OutDir>\exemples-<version>.zip and <zip>.sha256.

.PARAMETER BuildTree   Build tree holding modules\<m>\e2e_work (default: <work folder>\builds\main\build\dev when a work folder with "donnees" exists above the repository, else <repo>\out\build\release).
.PARAMETER RawCorpus   Folder of real RAW files with sources.json.
.PARAMETER RawBudgetMB Total size allowed for RAW files (smallest first). Default 60.
.PARAMETER MaxSampleKB Largest non-RAW sample taken. Default 1500.
#>
[CmdletBinding()]
param(
    [string]$BuildTree,
    [string]$RawCorpus,
    [string]$OutDir,
    [string]$Version,
    [int]$RawBudgetMB = 60,
    [int]$MaxSampleKB = 1500
)
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $OutDir) { $OutDir = Join-Path $Root 'out' }
# Defaults: the work folder layout (first parent holding "donnees", as tests/corpus/fetch_raw.ps1) or out\ of the repository.
$workspace = $null
$probe = Split-Path $Root -Parent
for ($i = 0; $i -lt 3 -and $probe; $i++) { if (Test-Path (Join-Path $probe 'donnees')) { $workspace = $probe; break }; $probe = Split-Path $probe -Parent }
if (-not $BuildTree) { $BuildTree = if ($workspace) { Join-Path $workspace 'builds\main\build\dev' } else { Join-Path $Root 'out\build\release' } }
if (-not $RawCorpus) { $RawCorpus = if ($workspace) { Join-Path $workspace 'donnees\corpus\raw' } else { Join-Path $Root 'out\work\donnees\corpus\raw' } }

if (-not $Version) {
    $Version = ([xml](Get-Content (Join-Path $Root 'ui\Directory.Build.props'))).Project.PropertyGroup.Version | Where-Object { $_ } | Select-Object -First 1
}
New-Item -ItemType Directory -Force $OutDir | Out-Null

# Image formats implemented, from formats.toml (video modules excluded).
$py = @'
import json, sys, tomllib
d = tomllib.load(open(sys.argv[1], "rb"))
print(json.dumps([{"id": f["id"], "name": f["name"], "module": f["module"], "ext": f["extensions"]}
    for f in d["format"] if f.get("implemented", True) and not f["module"].startswith("video")]))
'@
$formats = $py | python -I - (Join-Path $Root 'formats.toml') | ConvertFrom-Json

# Valid e2e samples: file -> has a decoded PNG next to it.
$dirs = @('legacy\formats_work', 'legacy\pnm_work', 'web\e2e_work\samples', 'heif\e2e_work\samples', 'heif\e2e_work_bpg\samples',
          'pro\e2e_work\samples', 'layers\e2e_work\samples', 'layers\e2e_work_xcf\samples', 'vector\e2e_work\samples', 'vector\e2e_ps_work')
$candidates = @()
foreach ($d in $dirs) {
    $dir = Join-Path $BuildTree "modules\$d"
    if (-not (Test-Path $dir)) { continue }
    $pngDir = if ((Split-Path $dir -Leaf) -eq 'samples') { Split-Path $dir -Parent } else { $dir }
    foreach ($f in Get-ChildItem $dir -File) {
        if ($f.Extension -in '.png', '.json', '.bin') { continue }
        $ok = (Test-Path (Join-Path $pngDir "$($f.Name).png")) -or (Test-Path (Join-Path $pngDir "$($f.Name).0.png"))
        if ($ok -and $f.Length -gt 20 -and $f.Length -le $MaxSampleKB * 1KB -and $f.Name -notmatch 'huge|bomb|junk|bad_|head|half|truncated|empty|fuzz') { $candidates += $f }
    }
}

$entries = New-Object System.Collections.Generic.List[object]
$missing = @()
$skipped = @()
$licenseOk = @('CC0-1.0', 'CC0', 'CC-BY-4.0', 'CC-BY-3.0', 'MIT', 'Unlicense', 'Public Domain')

function Short-Name([string]$n) { ($n -replace '\s*\(.*?\)', '' -replace '[\\/:*?"<>|]', '-').Trim() }

# RAW: smallest first within the budget, one file per extension.
$rawSources = @()
$sourcesFile = Join-Path $RawCorpus 'sources.json'
if (Test-Path $sourcesFile) { $rawSources = Get-Content $sourcesFile -Raw | ConvertFrom-Json }
$rawBudget = $RawBudgetMB * 1MB
$rawUsed = 0
$rawByExt = @{}
foreach ($s in ($rawSources | Sort-Object { (Get-Item (Join-Path $RawCorpus $_.name) -ErrorAction SilentlyContinue).Length })) {
    $path = Join-Path $RawCorpus $s.name
    if (-not (Test-Path $path)) { continue }
    $ext = [IO.Path]::GetExtension($s.name).ToLowerInvariant()
    if ($s.license -notin $licenseOk) { $skipped += "$($s.name): licence '$($s.license)' does not allow redistribution"; continue }
    $len = (Get-Item $path).Length
    if ($rawUsed + $len -gt $rawBudget) { $skipped += "$($s.name): over the $RawBudgetMB MB RAW budget ($([math]::Round($len/1MB,1)) MB)"; continue }
    if (-not $rawByExt.ContainsKey($ext)) { $rawByExt[$ext] = @{ Path = $path; License = $s.license; Source = $s.source }; $rawUsed += $len }
}

foreach ($fmt in $formats) {
    $first = $null
    foreach ($ext in $fmt.ext) {
        $src = $null; $alias = $false; $note = $null
        if ($fmt.module -eq 'raw') {
            if ($rawByExt.ContainsKey($ext)) { $src = $rawByExt[$ext].Path; $note = "$($rawByExt[$ext].License), $($rawByExt[$ext].Source)" }
        } else {
            $src = $candidates | Where-Object { $_.Extension -eq $ext } | Sort-Object Length -Descending | Select-Object -First 1
            if ($src) { $src = $src.FullName }
            elseif ($first) { $src = $first; $alias = $true }   # same format, same bytes, other extension
            elseif ($fmt.id -eq 'heif') {   # generic .heif: a HEIC file is a valid HEIF file
                $heic = $candidates | Where-Object { $_.Extension -eq '.heic' } | Sort-Object Length -Descending | Select-Object -First 1
                if ($heic) { $src = $heic.FullName; $alias = $true }
            }
        }
        if (-not $src) { $missing += $ext; continue }
        if (-not $first -and -not $alias) { $first = $src }
        $entries.Add([pscustomobject]@{
            Source = $src; Ext = $ext; Format = $fmt.id; Alias = $alias; Note = $note
            Name = ("{0} - {1}{2}" -f $ext.TrimStart('.').ToUpperInvariant(), (Short-Name $fmt.name), $ext) })
    }
}

# Build the zip in a staging folder.
$stage = Join-Path ([IO.Path]::GetTempPath()) ("omnicodec-samples-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $stage | Out-Null
$manifest = @()
foreach ($e in $entries) {
    $dest = Join-Path $stage $e.Name
    Copy-Item $e.Source $dest
    $manifest += [ordered]@{
        file = $e.Name; extension = $e.Ext; format = $e.Format
        sha256 = (Get-FileHash $dest -Algorithm SHA256).Hash.ToLowerInvariant()
        alias = [bool]$e.Alias; origin = $e.Note }
}
$manifest | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $stage 'manifest.json') -Encoding utf8
$zip = Join-Path $OutDir "exemples-$Version.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal
Remove-Item $stage -Recurse -Force
$hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $(Split-Path $zip -Leaf)" | Set-Content "$zip.sha256" -Encoding ascii

"{0}: {1:N1} MB, {2} files, sha256 {3}" -f $zip, ((Get-Item $zip).Length / 1MB), $entries.Count, $hash
"Aliases (same bytes, other extension): " + (($entries | Where-Object Alias | ForEach-Object Ext) -join ' ')
if ($missing) { "No sample for: " + ($missing -join ' ') }
if ($skipped) { "Left out:"; $skipped | ForEach-Object { "  $_" } }
