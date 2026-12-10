<#
.SYNOPSIS
    Clone the reference repositories of CLAUDE.md §16 into reference/ (shallow clones).
    reference/ is ignored by git and never built.

.PARAMETER Only
    Clone only the listed folder names (e.g. -Only wil,jxl-winthumb).
.PARAMETER Update
    Pull the repositories that are already cloned.
.PARAMETER Target
    Destination folder (default: <repo>eference). Use a short path when the repository sits
    in a deep folder: git fails on paths longer than 260 characters.
#>
[CmdletBinding()]
param(
    [string[]]$Only,
    [switch]$Update,
    [string]$Target
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
if (-not $Target) { $Target = Join-Path $Root 'reference' }
New-Item -ItemType Directory -Force $Target | Out-Null

$repos = [ordered]@{
    'OpenHEIC'                      = 'https://github.com/Devesh1312/OpenHEIC'
    'jxl-winthumb'                  = 'https://github.com/saschanaz/jxl-winthumb'
    'jxlrsWIC'                      = 'https://github.com/YRSB/jxlrsWIC'
    'maximilians-heic-image-viewer' = 'https://github.com/mtanabe-sj/maximilians-heic-image-viewer'
    'Thumbwright'                   = 'https://github.com/DailenG/Thumbwright'
    'QuickView'                     = 'https://github.com/justnullname/QuickView'
    'wic-imageglass-plugin'         = 'https://github.com/d2phap/wic-imageglass-plugin'
    'kimageformats'                 = 'https://github.com/KDE/kimageformats'
    'Icaros'                        = 'https://github.com/Xanashi/Icaros'
    'Windows-classic-samples'       = 'https://github.com/microsoft/Windows-classic-samples'
    'wil'                           = 'https://github.com/microsoft/wil'
    'pdfium-binaries'               = 'https://github.com/bblanchon/pdfium-binaries'
    'resvg'                         = 'https://github.com/linebender/resvg'
    'libheif'                       = 'https://github.com/strukturag/libheif'
    'grok'                          = 'https://github.com/GrokImageCompression/grok'
    'LibRaw'                        = 'https://github.com/LibRaw/LibRaw'
    'jxl-rs'                        = 'https://github.com/libjxl/jxl-rs'
    'vvdec'                         = 'https://github.com/fraunhoferhhi/vvdec'
    'media-autobuild_suite'         = 'https://github.com/m-ab-s/media-autobuild_suite'
}

$failed = @()
foreach ($name in $repos.Keys) {
    if ($Only -and $Only -notcontains $name) { continue }
    $dest = Join-Path $Target $name
    if (Test-Path (Join-Path $dest '.git')) {
        if ($Update) {
            Write-Host "update  $name"
            git -C $dest pull --ff-only --depth 1
            if ($LASTEXITCODE -ne 0) { $failed += $name }
        } else {
            Write-Host "present $name"
        }
        continue
    }
    Write-Host "clone   $name"
    # Windows-classic-samples is large: only check out the Shell samples.
    if ($name -eq 'Windows-classic-samples') {
        git -c core.longpaths=true clone -c core.longpaths=true --depth 1 --filter=blob:none --sparse $repos[$name] $dest
        if ($LASTEXITCODE -eq 0) { git -C $dest sparse-checkout set Samples/Win7Samples/winui/shell }
    } else {
        git -c core.longpaths=true clone --depth 1 -c core.longpaths=true $repos[$name] $dest
    }
    if ($LASTEXITCODE -ne 0) { $failed += $name }
}

if ($failed) {
    Write-Host "Failed: $($failed -join ', ')" -ForegroundColor Yellow
    exit 1
}
Write-Host "References in $Target" -ForegroundColor Green
