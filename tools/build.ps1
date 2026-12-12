<#
.SYNOPSIS
    Configure, build, test and package WICKit (CLAUDE.md §11.3).

.DESCRIPTION
    - checks the prerequisites (Visual Studio C++ tools, CMake, Ninja, Git, Python; Rust only for the
      vector module) and offers to install the missing ones with winget (-InstallMissing);
    - opens the Visual Studio developer environment for the requested architecture;
    - configures with a CMake preset, builds, runs the tests and installs into out/<preset>/package.

.PARAMETER Preset
    dev | release | full | minimal (CMakePresets.json).
.PARAMETER Modules
    Explicit module list (legacy, web, heif, raw, pro, layers, vector, video, video_pro).
    Overrides the preset's module selection: listed modules ON, others OFF.
.PARAMETER WithHevc
    Build the software HEVC plugins (FFmpeg, libde265).
.PARAMETER WithEncoders
    Build the WIC encoders.
.PARAMETER NoBundle
    Do not look for a prebuilt dependency bundle; build the dependencies with vcpkg.
.PARAMETER Arch
    x64 (default) or arm64 (cross-compiled; tests are skipped).
.PARAMETER Tests
    Test level (docs/TESTING.md §14.5), tests run in parallel:
      quick  (default) unit, e2e and registration tests, no fuzzing: after every development build;
      full   quick + every fuzzer for -FuzzSeconds (20 s): before merging into main;
      long   only the fuzzers (and the e2e tests that seed them) for -FuzzSeconds (3600 s): end of a
             milestone or overnight;
      none   build and package only.
.PARAMETER FuzzSeconds
    Duration of each fuzzer. Default: 20, or 3600 with -Tests long.
.PARAMETER Jobs
    Tests run at the same time. Default: the number of logical processors, at most one per 1.5 GB of RAM
    (an ASan fuzzer can use up to 2 GB).
.PARAMETER SkipTests
    Same as -Tests none (kept for older command lines).
.PARAMETER BuildRoot
    Folder for build trees and packages (default: <repo>\out). Use a short path when the
    repository sits in a deep folder: MSVC refuses object paths longer than ~250 characters.
.PARAMETER VcpkgBuildtrees
    Folder for vcpkg build trees (default: <work folder>\builds\vcpkg-buildtrees\<name> inside the work folder
    of LISEZMOI.md, else %LOCALAPPDATA%\WICKit\vcpkg-bt from the preset).
    Give each copy of the repository its own folder when several builds run at the same time.
.PARAMETER InstallMissing
    Install missing prerequisites with winget instead of only listing them.

.EXAMPLE
    .\tools\build.ps1 -Preset dev
.EXAMPLE
    .\tools\build.ps1 -Preset dev -Modules raw -Tests full
.EXAMPLE
    .\tools\build.ps1 -Preset release -Modules legacy,web -Arch arm64
#>
[CmdletBinding()]
param(
    [ValidateSet('dev', 'release', 'full', 'minimal')]
    [string]$Preset = 'dev',
    [ValidateSet('legacy', 'web', 'heif', 'raw', 'pro', 'layers', 'vector', 'video', 'video_pro')]
    [string[]]$Modules,
    [switch]$WithHevc,
    [switch]$WithEncoders,
    [switch]$NoBundle,
    [ValidateSet('x64', 'arm64')]
    [string]$Arch = 'x64',
    [ValidateSet('none', 'quick', 'full', 'long')]
    [string]$Tests = 'quick',
    [ValidateRange(1, 86400)]
    [int]$FuzzSeconds = 0,
    [ValidateRange(1, 256)]
    [int]$Jobs = 0,
    [switch]$SkipTests,
    [string]$BuildRoot,
    [string]$VcpkgBuildtrees,
    [switch]$InstallMissing
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Root = Split-Path -Parent $PSScriptRoot
$AllModules = 'legacy', 'web', 'heif', 'raw', 'pro', 'layers', 'vector', 'video', 'video_pro'

function Write-Step([string]$Message) {
    Write-Host "==> $Message" -ForegroundColor Cyan
}

function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
    Write-Host "    $Exe $($Arguments -join ' ')" -ForegroundColor DarkGray
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE"
    }
}

# --- Prerequisites --------------------------------------------------------------------------

function Find-VisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { return $null }
    $component = if ($Arch -eq 'arm64') { 'Microsoft.VisualStudio.Component.VC.Tools.ARM64' }
                 else { 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' }
    $path = & $vswhere -latest -products * -requires $component -property installationPath
    if ($path) { return ($path | Select-Object -First 1) }
    return $null
}

$needVector = ($Modules -and $Modules -contains 'vector') -or (-not $Modules -and $Preset -in 'release', 'full')
$missing = @()
$vsPath = Find-VisualStudio
if (-not $vsPath) {
    $missing += [pscustomobject]@{ Name = "Visual Studio Build Tools (C++ $Arch)"; Id = 'Microsoft.VisualStudio.2022.BuildTools' }
}
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { $missing += [pscustomobject]@{ Name = 'CMake'; Id = 'Kitware.CMake' } }
if (-not (Get-Command git -ErrorAction SilentlyContinue)) { $missing += [pscustomobject]@{ Name = 'Git'; Id = 'Git.Git' } }
if (-not (Get-Command python -ErrorAction SilentlyContinue)) { $missing += [pscustomobject]@{ Name = 'Python 3'; Id = 'Python.Python.3.12' } }
if ($needVector -and -not (Get-Command cargo -ErrorAction SilentlyContinue)) {
    $missing += [pscustomobject]@{ Name = 'Rust (cargo, for resvg)'; Id = 'Rustlang.Rustup' }
}

if ($missing) {
    if (-not $InstallMissing) {
        Write-Host 'Missing prerequisites:' -ForegroundColor Yellow
        foreach ($m in $missing) { Write-Host "  - $($m.Name)  (winget install --id $($m.Id) -e)" }
        Write-Host 'Run again with -InstallMissing to install them with winget.' -ForegroundColor Yellow
        if ($missing.Name -like 'Visual Studio*') {
            Write-Host 'Visual Studio Build Tools needs the "Desktop development with C++" workload (with CMake and vcpkg).'
        }
        exit 1
    }
    foreach ($m in $missing) {
        Write-Step "Installing $($m.Name) with winget"
        $wingetArgs = @('install', '--id', $m.Id, '-e', '--accept-package-agreements')
        if ($m.Id -eq 'Microsoft.VisualStudio.2022.BuildTools') {
            $wingetArgs += @('--override', '--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended')
        }
        Invoke-Checked 'winget' $wingetArgs
    }
    Write-Host 'Prerequisites installed. Open a new terminal (PATH changed) and run the script again.' -ForegroundColor Green
    exit 0
}

# --- Developer environment ------------------------------------------------------------------

if (-not $env:VSCMD_VER -or $env:VSCMD_ARG_TGT_ARCH -ne $Arch) {
    Write-Step "Opening the Visual Studio developer environment ($vsPath, $Arch)"
    # VsDevCmd.bat runs "vswhere.exe" by name from the Installer folder; when the current
    # folder is not searched (NoDefaultCurrentDirectoryInExePath), cmd prints
    # "'vswhere.exe' n'est pas reconnu". Put that folder on the PATH (the installed copy only).
    $installerDir = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
    if ((Test-Path (Join-Path $installerDir 'vswhere.exe')) -and ($env:PATH -split ';' -notcontains $installerDir)) {
        $env:PATH = "$installerDir;$env:PATH"
    }
    Import-Module (Join-Path $vsPath 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    $hostArch = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') { 'arm64' } else { 'amd64' }
    $targetArch = if ($Arch -eq 'x64') { 'amd64' } else { 'arm64' }
    Enter-VsDevShell -VsInstallPath $vsPath -SkipAutomaticLocation -DevCmdArguments "-arch=$targetArch -host_arch=$hostArch" | Out-Null
}
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    throw 'Ninja not found in the developer environment: add the "C++ CMake tools for Windows" component to Visual Studio.'
}
if (-not $env:VCPKG_ROOT) {
    $bundled = Join-Path $vsPath 'VC\vcpkg'
    if (Test-Path (Join-Path $bundled 'vcpkg.exe')) { $env:VCPKG_ROOT = $bundled }
    else { throw 'VCPKG_ROOT is not set and Visual Studio has no bundled vcpkg: install vcpkg and set VCPKG_ROOT.' }
}
Write-Host "    vcpkg: $env:VCPKG_ROOT"

# --- Dependency bundle (CLAUDE.md §11.2) ----------------------------------------------------

if (-not $NoBundle) {
    # Bundles are published by the CI from milestone 3 on; until then vcpkg builds the
    # dependencies locally (its binary cache keeps them between builds).
    Write-Host '    No prebuilt dependency bundle is published yet (milestone 3): dependencies are built by vcpkg.' -ForegroundColor Yellow
}

# --- Configure, build, test, install --------------------------------------------------------

Set-Location $Root
$suffix = if ($Arch -eq 'arm64') { '-arm64' } else { '' }
# Work folder (LISEZMOI.md): first parent holding "donnees". There, builds go to <workspace>\builds\<name>
# (name: "main" for depot\, else the worktree folder name) and vcpkg build trees next to them.
$workspace = $null
$probe = Split-Path $Root -Parent
for ($i = 0; $i -lt 3 -and $probe; $i++) {
    if (Test-Path (Join-Path $probe 'donnees')) { $workspace = $probe; break }
    $probe = Split-Path $probe -Parent
}
$leaf = Split-Path $Root -Leaf
$workName = if ($leaf -eq 'depot') { 'main' } else { $leaf }
if (-not $BuildRoot) { $BuildRoot = if ($workspace) { Join-Path $workspace "builds\$workName" } else { Join-Path $Root 'out' } }
if (-not $VcpkgBuildtrees -and $workspace) { $VcpkgBuildtrees = Join-Path $workspace "builds\vcpkg-buildtrees\$workName" }
$buildDir = Join-Path $BuildRoot "build\$Preset$suffix"
$packageDir = Join-Path $BuildRoot "$Preset$suffix\package"
if ($buildDir.Length -gt 130) {
    Write-Host "    Warning: the build folder path is $($buildDir.Length) characters long; if cl.exe fails with C1083, pass -BuildRoot with a shorter path." -ForegroundColor Yellow
}

$configure = @('--preset', $Preset, '-B', $buildDir, "-DCMAKE_INSTALL_PREFIX=$packageDir")
if ($Arch -eq 'arm64') { $configure += '-DVCPKG_TARGET_TRIPLET=arm64-windows-static' }
if ($Modules) {
    foreach ($m in $AllModules) {
        $state = if ($Modules -contains $m) { 'ON' } else { 'OFF' }
        $configure += "-DWICKIT_MODULE_$($m.ToUpperInvariant())=$state"
    }
}
if ($VcpkgBuildtrees) { $configure += "-DVCPKG_INSTALL_OPTIONS=--x-buildtrees-root=$VcpkgBuildtrees" }
# vcpkg binary cache (CLAUDE.md §11.2): a library already built with the same ABI hash is restored from the
# cache instead of being compiled again. Explicit local folder unless the caller set VCPKG_BINARY_SOURCES
# (e.g. a NuGet feed in CI).
if (-not $env:VCPKG_BINARY_SOURCES) {
    $cache = Join-Path $env:LOCALAPPDATA 'vcpkg\archives'
    New-Item -ItemType Directory -Force $cache | Out-Null
    $env:VCPKG_BINARY_SOURCES = "clear;files,$cache,readwrite"
}
Write-Step "vcpkg binary cache: $env:VCPKG_BINARY_SOURCES"
if ($WithHevc) { $configure += '-DWICKIT_HEVC_SOFTWARE=ON' }
if ($SkipTests) { $Tests = 'none' }
if ($FuzzSeconds -eq 0) { $FuzzSeconds = if ($Tests -eq 'long') { 3600 } else { 20 } }
# Always passed, so that a long run does not leave 3600 s in the cache for the next quick run. Ignored
# (without a warning) by presets that build no test.
$configure += "-DWICKIT_FUZZ_SECONDS=$FuzzSeconds", '--no-warn-unused-cli'
if ($WithEncoders) { $configure += '-DWICKIT_ENCODERS=ON' }

Write-Step "Configuring ($Preset, $Arch)"
Invoke-Checked 'cmake' $configure

Write-Step 'Building'
Invoke-Checked 'cmake' @('--build', $buildDir)

if ($Tests -eq 'none' -or $Arch -eq 'arm64') {
    Write-Host '    Tests skipped.' -ForegroundColor Yellow
} else {
    if ($Jobs -eq 0) {
        $ramGb = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB
        $Jobs = [Math]::Max(1, [Math]::Min([Environment]::ProcessorCount, [int][Math]::Floor($ramGb / 1.5)))
    }
    # Labels set by cmake/WickitTesting.cmake: unit, e2e, registration, fuzz, and the module name.
    $selection = @(switch ($Tests) {
        'quick' { @('-LE', 'fuzz') }
        'full' { @() }
        'long' { @('-L', 'fuzz') } # the seeding e2e tests are added as fixtures
    })
    Write-Step "Testing: level $Tests, $Jobs in parallel$(if ($Tests -ne 'quick') { ", fuzz $FuzzSeconds s" })"
    Invoke-Checked 'ctest' (@('--test-dir', $buildDir, '--output-on-failure', '-j', $Jobs) + $selection)
}

Write-Step "Installing into $packageDir"
Invoke-Checked 'cmake' @('--install', $buildDir)

Write-Host "Done: $packageDir" -ForegroundColor Green
