<#
.SYNOPSIS
    Copies the licence texts of the shipped dependencies into <Destination>\licenses (docs/LICENSING.md section 8).

.DESCRIPTION
    Reads <VcpkgInstalled>\share\<port>\copyright for every port that ends up in a shipped binary, copies the
    folder to <Destination>\licenses\<port>\, adds LICENSE and THIRD_PARTY_NOTICES.md, and writes
    licenses\INDEX.txt (port, declared licence, files). Test-only ports (encoders used by make_*_samples) are skipped.
    Fails when a shipped port has no copyright file.

.PARAMETER VcpkgInstalled  The vcpkg_installed triplet folder, e.g. out\build\release\vcpkg_installed\x64-windows-static.
.PARAMETER Destination     Package folder (the one holding tools\ and modules\).
.PARAMETER Extra           More ports to include (names of folders under share\).
.PARAMETER KeepTestPorts   Also copy the test-only ports.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string]$VcpkgInstalled,
    [Parameter(Mandatory)] [string]$Destination,
    [string[]]$Extra = @(),
    [switch]$KeepTestPorts
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$share = Join-Path $VcpkgInstalled 'share'
if (-not (Test-Path $share)) { throw "No share folder in '$VcpkgInstalled'." }

# Ports that are linked into a shipped DLL or shipped next to it (docs/LICENSING.md section 3).
$shipped = @(
    'wil', 'nlohmann-json', 'libwebp', 'libjxl', 'highway', 'brotli', 'lcms', 'libflif', 'libheif', 'dav1d',
    'openexr', 'imath', 'openjph', 'libdeflate', 'zstd', 'openjpeg', 'minizip-ng', 'libspng', 'zlib',
    'resvg', 'pdfium-binaries', 'libraw', 'jasper', 'ffmpeg'
)
# Only used by the test sample generators, never shipped.
$testOnly = @('aom', 'libavif', 'libbpg', 'libyuv', 'libpng', 'libjpeg-turbo', 'x265')

# Declared licences (vcpkg.json of the port; chosen option when dual-licensed).
$declared = @{
    'wil' = 'MIT'; 'nlohmann-json' = 'MIT'; 'libwebp' = 'BSD-3-Clause'; 'libjxl' = 'BSD-3-Clause';
    'highway' = 'Apache-2.0 OR BSD-3-Clause'; 'brotli' = 'MIT'; 'lcms' = 'MIT'; 'libflif' = 'Apache-2.0 (flif_dec only)';
    'libheif' = 'LGPL-3.0-only (separate DLL heif.dll)'; 'dav1d' = 'BSD-2-Clause'; 'openexr' = 'BSD-3-Clause';
    'imath' = 'BSD-3-Clause'; 'openjph' = 'BSD-2-Clause'; 'libdeflate' = 'MIT'; 'zstd' = 'BSD-3-Clause (GPL-2.0 option not used)';
    'openjpeg' = 'BSD-2-Clause'; 'minizip-ng' = 'Zlib'; 'libspng' = 'BSD-2-Clause'; 'zlib' = 'Zlib';
    'resvg' = 'MIT (Apache-2.0 OR MIT)'; 'pdfium-binaries' = 'BSD-3-Clause AND Apache-2.0 AND MIT (+ bundled components)';
    'libraw' = 'LGPL-2.1 (option chosen; CDDL-1.0 not used) + BSD-3-Clause'; 'jasper' = 'JasPer-2.0';
    'ffmpeg' = 'LGPL-2.1-or-later (only in heif-ffmpegdec.dll, full/dev presets)'
}

$out = Join-Path $Destination 'licenses'
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force $out | Out-Null

$ports = @($shipped) + @($Extra)
if ($KeepTestPorts) { $ports += $testOnly }
$index = New-Object System.Collections.Generic.List[string]
$missing = New-Object System.Collections.Generic.List[string]

foreach ($p in $ports | Select-Object -Unique) {
    $src = Join-Path $share $p
    $copyright = Join-Path $src 'copyright'
    if (-not (Test-Path $copyright)) {
        # A port that is not installed in this configuration (e.g. ffmpeg in the release preset) is skipped silently.
        if (-not (Test-Path $src) -and ($p -in @('ffmpeg', 'jasper'))) { continue }
        $missing.Add($p); continue
    }
    $dst = Join-Path $out $p
    New-Item -ItemType Directory -Force $dst | Out-Null
    # copyright, plus licenses\*.txt of pdfium-binaries and crates.txt of resvg.
    foreach ($name in 'copyright', 'licenses', 'crates.txt') {
        $item = Join-Path $src $name
        if (Test-Path $item) { Copy-Item $item $dst -Recurse -Force }
    }
    $files = (Get-ChildItem $dst -Recurse -File | ForEach-Object { $_.FullName.Substring($dst.Length + 1) }) -join ', '
    $lic = if ($declared.ContainsKey($p)) { $declared[$p] } else { '(see files)' }
    $index.Add(('{0,-18} {1,-70} {2}' -f $p, $lic, $files))
}

if ($missing.Count) { throw "No share\<port>\copyright for: $($missing -join ', ')" }

foreach ($f in 'LICENSE', 'LICENSE-EXCEPTION.md', 'THIRD_PARTY_NOTICES.md') {
    Copy-Item (Join-Path $Root $f) (Join-Path $Destination $f) -Force
}
# Texts of the licences cited by name in THIRD_PARTY_NOTICES.md that no port ships (GPL-3.0 of the project itself).
Copy-Item (Join-Path $Root 'LICENSE') (Join-Path $out 'WICKit-GPL-3.0.txt') -Force

$header = @(
    'WICKit - licences of the bundled third-party components',
    'WICKit itself: GPL-3.0-or-later (see ..\LICENSE). Notices: ..\THIRD_PARTY_NOTICES.md. Analysis: docs/LICENSING.md.',
    'Source code of WICKit and of the modified ports (libheif, ffmpeg, libraw, resvg, libflif): see the repository.',
    '',
    ('{0,-18} {1,-70} {2}' -f 'component', 'licence', 'files')
)
Set-Content -Path (Join-Path $out 'INDEX.txt') -Value ($header + $index) -Encoding UTF8
Write-Host "licenses: $($index.Count) components -> $out"
