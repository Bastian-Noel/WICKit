<#
.SYNOPSIS
    Publishes the single WICKit.exe (docs/INSTALLER.md §10.1): the WinUI app, self-contained, with the
    runtime package (wickit.exe + module DLLs) embedded as a resource.

.DESCRIPTION
    1. Takes the C++ package built by tools\build.ps1 (<BuildRoot>\<preset>\package: tools\, modules\).
       Kept: tools\wickit.exe, tools\wickitconvert.exe and every file of modules\ (wickitprobe.exe, a development tool, is left out).
    2. Writes package.zip and package.json (version of the app, SHA-256 of every file) in the work folder.
    3. dotnet publish of WICKit.App as one self-contained exe, with both files embedded
       (WICKit.Core.EmbeddedPackage reads, extracts and checks them).
    4. Checks the result: the exe exists, holds the package, starts and shows a window.

.PARAMETER Package
    C++ package folder (holds tools\wickit.exe and modules\).
.PARAMETER Output
    Folder of the published WICKit.exe. Default: <work folder>\builds\app\<Arch>.
.PARAMETER Arch
    x64 (default) or arm64.
.PARAMETER AllowAsan
    Accept a package built with AddressSanitizer (preset dev): for local tests only, never for distribution.
.PARAMETER NoSmokeTest
    Do not start the published exe.

.EXAMPLE
    .\ui\tools\publish-app.ps1 -Package out\release\package
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string]$Package,
    [string]$Output,
    [ValidateSet('x64', 'arm64')] [string]$Arch = 'x64',
    [switch]$AllowAsan,
    [switch]$NoSmokeTest
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$WorkFolder = Split-Path $Repo -Parent # LISEZMOI.md layout: <work folder>\depot or <work folder>\branches\<name>
if (Test-Path (Join-Path (Split-Path $WorkFolder -Parent) 'builds')) { $WorkFolder = Split-Path $WorkFolder -Parent }
if (-not (Test-Path (Join-Path $WorkFolder 'builds'))) { $WorkFolder = Join-Path $Repo 'out' }
if (-not $Output) { $Output = Join-Path $WorkFolder "builds\app\$Arch" }
$Work = Join-Path $WorkFolder "builds\app\work-$Arch"

$Package = (Resolve-Path $Package).Path
$cli = Join-Path $Package 'tools\wickit.exe'
$modules = Join-Path $Package 'modules'
if (-not (Test-Path $cli) -or -not (Test-Path $modules)) { throw "Not a package folder (tools\wickit.exe, modules\): $Package" }

# Files of the embedded package, by their path in the zip.
$files = [ordered]@{ 'tools/wickit.exe' = $cli }
$toolsDir = Join-Path $Package 'tools'
$convert = Join-Path $toolsDir 'wickitconvert.exe' # windowless converter run by the Explorer context menu (§6.5)
if (Test-Path $convert) { $files['tools/wickitconvert.exe'] = $convert }
foreach ($f in Get-ChildItem $toolsDir -File -Filter '*.dll') { $files["tools/$($f.Name)"] = $f.FullName } # e.g. the ASan runtime
foreach ($f in Get-ChildItem $modules -File -Recurse) {
    $rel = $f.FullName.Substring($modules.Length + 1).Replace('\', '/')
    $files["modules/$rel"] = $f.FullName
}
$icons = Join-Path $Package 'icons'
if (Test-Path $icons) {
    foreach ($f in Get-ChildItem $icons -File -Filter '*.ico') { $files["icons/$($f.Name)"] = $f.FullName } # the icon pack (§6.4)
}
$asan = @($files.Keys | Where-Object { $_ -like '*clang_rt.asan*' })
if ($asan -and -not $AllowAsan) {
    throw "The package was built with AddressSanitizer ($($asan -join ', ')): use the release preset, or -AllowAsan for a local test."
}

# Version: project(VERSION) of the root CMakeLists.txt, the single source read by the app, the CLI and vcpkg.json.
$cmake = Get-Content -Raw (Join-Path $Repo 'CMakeLists.txt')
if ($cmake -notmatch 'project\(WICKit\s+VERSION\s+(\d+\.\d+\.\d+)') { throw 'No project(WICKit VERSION x.y.z) in CMakeLists.txt' }
$version = $Matches[1]

Write-Host "==> Package $version : $($files.Count) files from $Package"
if (Test-Path $Work) { Remove-Item $Work -Recurse -Force }
New-Item -ItemType Directory -Force $Work | Out-Null
$zipPath = Join-Path $Work 'package.zip'
$manifestPath = Join-Path $Work 'package.json'

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$hashes = [ordered]@{}
$zip = [System.IO.Compression.ZipFile]::Open($zipPath, 'Create')
try {
    foreach ($name in $files.Keys) {
        $hashes[$name] = (Get-FileHash $files[$name] -Algorithm SHA256).Hash
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $files[$name], $name, 'Optimal')
    }
} finally { $zip.Dispose() }
@{ version = $version; files = $hashes } | ConvertTo-Json -Depth 3 | Set-Content $manifestPath -Encoding utf8NoBOM
Write-Host ("    package.zip: {0:N1} MB" -f ((Get-Item $zipPath).Length / 1MB))

Write-Host "==> dotnet publish (single file, $Arch)"
$proj = Join-Path $Repo 'ui\src\WICKit.App\WICKit.App.csproj'
$publishArgs = @('publish', $proj, '-c', 'Release', '-r', "win-$Arch", "-p:Platform=$Arch", '--self-contained', 'true',
    '-p:PublishSingleFile=true', '-p:IncludeNativeLibrariesForSelfExtract=true', '-p:EnableCompressionInSingleFile=true',
    "-p:WickitPackageZip=$zipPath", "-p:WickitPackageManifest=$manifestPath", '-o', $Output, '-nologo', '-v', 'quiet')
& dotnet @publishArgs
if ($LASTEXITCODE -ne 0) { throw "dotnet publish failed ($LASTEXITCODE)" }

$exe = Join-Path $Output 'WICKit.exe'
if (-not (Test-Path $exe)) { throw "WICKit.exe not produced in $Output" }
$others = @(Get-ChildItem $Output -File | Where-Object { $_.Extension -in '.dll', '.exe' -and $_.Name -ne 'WICKit.exe' })
if ($others) { Write-Host "    Warning: files next to the exe (not single-file): $($others.Name -join ', ')" -ForegroundColor Yellow }
Write-Host ("    {0} ({1:N1} MB)" -f $exe, ((Get-Item $exe).Length / 1MB))

if (-not $NoSmokeTest -and $Arch -eq 'x64') {
    Write-Host '==> Smoke test: start, wait for the window, close'
    $p = Start-Process $exe -PassThru
    try {
        $deadline = (Get-Date).AddSeconds(30)
        while ((Get-Date) -lt $deadline -and -not $p.HasExited -and $p.MainWindowHandle -eq 0) { Start-Sleep -Milliseconds 500; $p.Refresh() }
        if ($p.HasExited) { throw "WICKit.exe exited at startup (code $($p.ExitCode))" }
        if ($p.MainWindowHandle -eq 0) { throw 'WICKit.exe shows no window after 30 s' }
        Write-Host "    window '$($p.MainWindowTitle)' shown"
    } finally {
        if (-not $p.HasExited) { [void]$p.CloseMainWindow(); if (-not $p.WaitForExit(5000)) { $p.Kill() } }
    }
}
Write-Host "Done: $exe" -ForegroundColor Green
