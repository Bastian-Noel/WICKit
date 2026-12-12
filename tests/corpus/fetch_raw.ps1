<#
.SYNOPSIS
    Downloads the camera RAW samples used by the img_raw tests (raw.pixls.us, CC0 only).

.DESCRIPTION
    One small file per brand / container, chosen from the raw.pixls.us repository listing
    (json/getrepository.php?set=all, licence "CC0 1.0"). Every file is checked against the
    SHA-256 published by raw.pixls.us before it is kept; a mismatch deletes it and fails.
    Files already present with the right hash are not downloaded again.
    The corpus is not versioned (CLAUDE.md §14.2): tests skip when the folder is missing.

.PARAMETER Target
    Destination folder (default: <work folder>\donnees\corpus\raw, the work folder being the first parent of
    the repository that holds "donnees"; else <repository>\out\work\donnees\corpus\raw, like WICKIT_WORKSPACE).
#>
[CmdletBinding()]
param(
    [string]$Target
)

if (-not $Target) {
    $repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
    $workspace = Join-Path $repo 'out\work'
    $probe = Split-Path $repo -Parent
    for ($i = 0; $i -lt 3 -and $probe; $i++) {
        if (Test-Path (Join-Path $probe 'donnees')) { $workspace = $probe; break }
        $probe = Split-Path $probe -Parent
    }
    $Target = Join-Path $workspace 'donnees\corpus\raw'
}

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# Local name | raw.pixls.us URL | SHA-256 (from raw.pixls.us) | camera / mode
$Samples = @(
    @{ Name = 'canon_eos20d.cr2';       Sha = 'db78660d48589130d99e0bc621424851eb0f84df052634fb5bc89c7a02fe7033'
       Url = 'https://raw.pixls.us/getfile.php/1018/nice/Canon - EOS 20D - RAW (3:2).CR2' }
    @{ Name = 'canon_eosr6.cr3';        Sha = '74abb0a113d075ad9887a058082f40dd2a938c4813a08474d82356f11a027778'
       Url = 'https://raw.pixls.us/getfile.php/4659/nice/Canon - EOS R6 - 3:2.CR3' }
    @{ Name = 'nikon_d500.nef';         Sha = '290ea97c0aa0f490cc1eca0bbfb68048f20219bd921682907d04a8bf8a6bcc70'
       Url = 'https://raw.pixls.us/getfile.php/2518/nice/Nikon - D500 - 12bit 12bit compressed (Lossless) (3:2).NEF' }
    @{ Name = 'sony_ilce7s.arw';        Sha = 'a35ebb2fbec929daa5beb20d1ce5c15a8aac7b1a7a231455387f3df8a7442e07'
       Url = 'https://raw.pixls.us/getfile.php/1582/nice/Sony - ILCE-7S - 14bit 14bit compressed (3:2).ARW' }
    # Not a DNG at all: a JFIF JPEG named .dng on raw.pixls.us. LibRaw refuses it; kept as a
    # negative case (a non-RAW file with a RAW extension must fail cleanly).
    @{ Name = 'samsung_smg973u.dng';    Sha = '6492b7e0ac8e012524c0c83606a104cc9bf3b68f30fa60c7b73ffbe4dc584ab1'
       Url = 'https://raw.pixls.us/getfile.php/3839/nice/Samsung - SM-G973U - 16bit 16bit (2.1132075471698).dng' }
    @{ Name = 'apple_iphonexs.dng';     Sha = '50bc64ee8cfbbfb6c0531e29ab428ff985506a16fe2d1d2e74656f21b54505f6'
       Url = 'https://raw.pixls.us/getfile.php/3372/nice/Apple - iPhone XS - 16bit (4:3).dng' }
    @{ Name = 'olympus_e3.orf';         Sha = 'ba4605bbd9fe9b77971da444bcdb1698904c0ad4ebdf9dd42dd45ab255f3f6d4'
       Url = 'https://raw.pixls.us/getfile.php/1803/nice/Olympus - E-3 - 16bit (4:3).ORF' }
    @{ Name = 'fujifilm_s5000.raf';     Sha = 'dabd5e74521a6980156be9fd4b88d0c37b0fe4d0e0e6f5c12db8cffff1b76297'
       Url = 'https://raw.pixls.us/getfile.php/2726/nice/Fujifilm - FinePix S5000 - 4:3.RAF' }
    @{ Name = 'panasonic_lx7.rw2';      Sha = '1e4ece67069fb8cb8dc63993386567fd42688df63da214ecaa9615d20ec74987'
       Url = 'https://raw.pixls.us/getfile.php/7009/nice/Panasonic - DMC-LX7 - 4:3.RW2' }
    @{ Name = 'pentax_k10d.pef';        Sha = 'e35ae4154a468be3154f5f462e884ba5941f010d3e8f23d347fbec14809f44d3'
       Url = 'https://raw.pixls.us/getfile.php/2239/nice/Pentax - K10D - 12bit 12bit compressed (3:2).PEF' }
    @{ Name = 'samsung_nx500.srw';      Sha = '156e43118811bcecb6fcc600b5f41ee1773c4f00b6a5b2dd72e177e35f6596ab'
       Url = 'https://raw.pixls.us/getfile.php/3668/nice/Samsung - NX500 - 12bit 12bit normal compression (3:2).SRW' }
    @{ Name = 'sigma_dp1.x3f';          Sha = '44508f7df4191aacaecb6461e1841dae002e5b71a4f95a00aa3f52d1c6d6bc5f'
       Url = 'https://raw.pixls.us/getfile.php/1116/nice/Sigma - DP1 - 3:2.X3F' }
)

New-Item -ItemType Directory -Force -Path $Target | Out-Null
$manifest = @()
foreach ($s in $Samples) {
    $dest = Join-Path $Target $s.Name
    $ok = (Test-Path $dest) -and ((Get-FileHash -Algorithm SHA256 $dest).Hash -eq $s.Sha.ToUpperInvariant())
    if (-not $ok) {
        $uri = [System.Uri]::new($s.Url).AbsoluteUri   # escapes spaces and parentheses-safe characters
        Write-Host "download $($s.Name)  <-  $uri"
        $tmp = "$dest.part"
        Invoke-WebRequest -Uri $uri -OutFile $tmp -UseBasicParsing
        $hash = (Get-FileHash -Algorithm SHA256 $tmp).Hash
        if ($hash -ne $s.Sha.ToUpperInvariant()) {
            Remove-Item $tmp -Force
            throw "$($s.Name): SHA-256 mismatch ($hash, expected $($s.Sha))"
        }
        Move-Item -Force $tmp $dest
    }
    else {
        Write-Host "ok       $($s.Name)"
    }
    $manifest += [pscustomobject]@{ name = $s.Name; url = $s.Url; sha256 = $s.Sha; license = 'CC0-1.0'; source = 'raw.pixls.us' }
}
$manifest | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $Target 'sources.json')
$total = ($Samples | ForEach-Object { (Get-Item (Join-Path $Target $_.Name)).Length } | Measure-Object -Sum).Sum
Write-Host ("{0} files, {1:N1} MB in {2}" -f $Samples.Count, ($total / 1MB), $Target)
