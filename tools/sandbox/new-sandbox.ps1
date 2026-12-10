<#
.SYNOPSIS
    Generate tools/sandbox/omnicodec.wsb (Windows Sandbox configuration, CLAUDE.md §2 rule 6).

.DESCRIPTION
    Windows Sandbox needs absolute host paths, so the .wsb file is generated per machine
    (and ignored by git). The sandbox gets:
      - the package folder, read-only, at C:\OmniCodec\package;
      - the test corpus, read-only, at C:\OmniCodec\corpus;
      - a writable results folder, at C:\OmniCodec\results (host: out\sandbox-results).
    Networking is disabled. Windows Sandbox must be enabled
    (Windows features > "Windows Sandbox", Pro/Enterprise editions).

.PARAMETER Preset
    Package to map (out\<preset>\package). Default: dev.
.PARAMETER Launch
    Start the sandbox after generating the file.
#>
[CmdletBinding()]
param(
    [string]$Preset = 'dev',
    [switch]$Launch
)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$package = Join-Path $Root "out\$Preset\package"
$corpus = Join-Path $Root 'tests\corpus'
$results = Join-Path $Root 'out\sandbox-results'

if (-not (Test-Path $package)) { throw "Package not found: $package (run tools\build.ps1 -Preset $Preset first)" }
New-Item -ItemType Directory -Force $results | Out-Null

function ConvertTo-XmlText([string]$Text) { [System.Security.SecurityElement]::Escape($Text) }

$wsb = @"
<Configuration>
  <Networking>Disable</Networking>
  <VGpu>Enable</VGpu>
  <ClipboardRedirection>Enable</ClipboardRedirection>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>$(ConvertTo-XmlText $package)</HostFolder>
      <SandboxFolder>C:\OmniCodec\package</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>$(ConvertTo-XmlText $corpus)</HostFolder>
      <SandboxFolder>C:\OmniCodec\corpus</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>$(ConvertTo-XmlText $results)</HostFolder>
      <SandboxFolder>C:\OmniCodec\results</SandboxFolder>
      <ReadOnly>false</ReadOnly>
    </MappedFolder>
  </MappedFolders>
  <LogonCommand>
    <Command>explorer.exe C:\OmniCodec</Command>
  </LogonCommand>
</Configuration>
"@

$out = Join-Path $PSScriptRoot 'omnicodec.wsb'
Set-Content -Path $out -Value $wsb -Encoding UTF8
Write-Host "Generated $out" -ForegroundColor Green
if ($Launch) { Start-Process $out }
