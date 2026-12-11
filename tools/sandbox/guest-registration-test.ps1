<#
.SYNOPSIS
    Runs INSIDE Windows Sandbox (as System): real registration test of the OmniCodec package.
    Never run it on a real machine: it writes HKLM. Started by tools\sandbox\test-registration.ps1.

.DESCRIPTION
    Mapped folders (see test-registration.ps1):
      C:\OmniCodec\package  (read-only)  package built by tools\build.ps1
      C:\OmniCodec\input    (read-only)  samples\ (legacy files), web\ (WebP, JPEG XL, FLIF) and targets.json
      C:\OmniCodec\results  (writable)   log, PNG outputs, result.json, done marker
    Steps: snapshot the registry keys we touch, `omnicodec runtime install --from <package> --json`
    (copy to C:\Program Files\OmniCodec + Settings > Apps entry), decode samples before installing,
    `omnicodec install`, `doctor`, decode samples through WIC (system mode: Windows chooses the
    decoder), `status --json` (wic_choice with the samples), regsvr32 /u then regsvr32,
    `omnicodec uninstall --all --json` from the runtime: registry identical to the snapshot, Apps entry
    and runtime folder gone. Every --json output must parse with ConvertFrom-Json.
    img_web: default selection (an extension Windows already decodes is not taken), then a
    forced install of .webp/.jxl to record which decoder WIC picks when both are registered,
    then removal (Windows' decoder must be back; .flif, which Windows never decodes, stays ours).
#>
param(
    # Stop after the decoding checks and leave the codecs installed (manual Explorer check).
    [switch]$KeepInstalled
)
$ErrorActionPreference = 'Continue'
$results = 'C:\OmniCodec\results'
$log = Join-Path $results 'registration.log'
$dir = 'C:\Program Files\OmniCodec'
$checks = [System.Collections.Generic.List[object]]::new()

function Write-Log([string]$Text) { Add-Content -Path $log -Value $Text -Encoding UTF8 }
function Test-Check([string]$Name, [bool]$Ok, [string]$Detail = '') {
    $checks.Add([pscustomobject]@{ name = $Name; ok = $Ok; detail = $Detail })
    Write-Log ("[{0}] {1} {2}" -f ($(if ($Ok) { 'OK  ' } else { 'FAIL' }), $Name, $Detail))
}
# Runs omnicodec with --json: stdout must be exactly one JSON document (ConvertFrom-Json), stderr is text.
function Invoke-Json([string]$Exe, [string[]]$Arguments) {
    $errFile = Join-Path $env:TEMP 'omnicodec-stderr.txt'
    $out = & $Exe @Arguments '--json' 2> $errFile | Out-String
    $code = $LASTEXITCODE
    Write-Log "`$ $(Split-Path $Exe -Leaf) $($Arguments -join ' ') --json  -> exit $code"
    Write-Log $out.TrimEnd()
    if (Test-Path $errFile) { Write-Log ((Get-Content $errFile -Raw) + '').TrimEnd() }
    $doc = $null
    try { $doc = $out | ConvertFrom-Json -ErrorAction Stop } catch { $doc = $null }
    Test-Check "json parses: $($Arguments[0]) $($Arguments[1])" ($null -ne $doc) "exit $code"
    [pscustomobject]@{ Code = $code; Doc = $doc; Output = $out }
}
$appsKey = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OmniCodec'

function Invoke-Tool([string]$Exe, [string[]]$Arguments) {
    $out = & $Exe @Arguments 2>&1 | Out-String
    $code = $LASTEXITCODE
    Write-Log "`$ $(Split-Path $Exe -Leaf) $($Arguments -join ' ')  -> exit $code"
    Write-Log $out.TrimEnd()
    [pscustomobject]@{ Code = $code; Output = $out }
}

# Registry state of every key OmniCodec may touch (extensions of the legacy and web modules + our CLSIDs).
function Get-Snapshot([string[]]$Extensions, [string[]]$Clsids) {
    $paths = @()
    foreach ($e in $Extensions) {
        $paths += "HKLM:\SOFTWARE\Classes\$e"
        $paths += "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\$e"
    }
    foreach ($c in $Clsids) {
        $paths += "HKLM:\SOFTWARE\Classes\CLSID\$c"
        $paths += "HKLM:\SOFTWARE\Classes\CLSID\{7ED96837-96F0-4812-B211-F13C24117ED3}\Instance\$c"
    }
    $lines = [System.Collections.Generic.List[string]]::new()
    foreach ($p in $paths) {
        if (-not (Test-Path $p)) { $lines.Add("$p <absent>"); continue }
        foreach ($k in @(Get-Item $p) + @(Get-ChildItem $p -Recurse -ErrorAction SilentlyContinue)) {
            $lines.Add("[$($k.Name)]")
            foreach ($n in $k.GetValueNames()) {
                $v = $k.GetValue($n, $null, 'DoNotExpandEnvironmentNames')
                if ($v -is [byte[]]) { $v = [BitConverter]::ToString($v) }
                $lines.Add("  $n = $($k.GetValueKind($n)) $v")
            }
        }
    }
    $km = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\KindMap'
    foreach ($e in $Extensions) { $lines.Add("KindMap $e = $($km.$e)") }
    $lines -join "`n"
}

Set-Content -Path $log -Value "OmniCodec registration test - $(Get-Date -Format s) - $([Environment]::OSVersion.VersionString)" -Encoding UTF8
try {
    New-Item -ItemType Directory -Force (Join-Path $results 'png') | Out-Null

    # Extensions and CLSIDs of the module, computed on the host from formats.toml.
    $targets = Get-Content 'C:\OmniCodec\input\targets.json' -Raw | ConvertFrom-Json
    $exts = @($targets.extensions)
    $clsids = @($targets.clsids)
    Write-Log "extensions: $($exts -join ' ')  clsids: $($clsids.Count)"

    $before = Get-Snapshot $exts $clsids
    Set-Content (Join-Path $results 'snapshot-before.txt') $before -Encoding UTF8
    Test-Check 'before: no Apps entry, no runtime folder' (-not (Test-Path $appsKey) -and -not (Test-Path $dir))

    # Runtime: the package CLI copies itself to Program Files and adds the Settings > Apps entry.
    $pkgCli = 'C:\OmniCodec\package\tools\omnicodec.exe'
    $r = Invoke-Json $pkgCli @('list')
    Test-Check 'list --json' ($r.Code -eq 0 -and @($r.Doc.modules).Count -gt 0)
    $r = Invoke-Json $pkgCli @('runtime', 'install', '--from', 'C:\OmniCodec\package', '--progress')
    Test-Check 'runtime install' ($r.Code -eq 0 -and $r.Doc.ok -eq $true -and $null -eq $r.Doc.error) $r.Doc.message
    Test-Check 'runtime install: path' ($r.Doc.runtime.path -eq $dir) "$($r.Doc.runtime.path)"
    $omnicodec = Join-Path $dir 'tools\omnicodec.exe'
    $omniprobe = Join-Path $dir 'tools\omniprobe.exe'
    $dll = Join-Path $dir 'modules\img_legacy.dll'
    Test-Check 'package copied' ((Test-Path $omnicodec) -and (Test-Path $omniprobe) -and (Test-Path $dll))
    $apps = Get-ItemProperty $appsKey -ErrorAction SilentlyContinue
    Test-Check 'Apps entry present' ($null -ne $apps)
    if ($apps) {
        Test-Check 'Apps: DisplayName' ($apps.DisplayName -eq 'OmniCodec') "$($apps.DisplayName)"
        Test-Check 'Apps: InstallLocation' ($apps.InstallLocation -eq $dir) "$($apps.InstallLocation)"
        Test-Check 'Apps: UninstallString' ($apps.UninstallString -eq "`"$omnicodec`" uninstall --all --elevate") "$($apps.UninstallString)"
        Test-Check 'Apps: EstimatedSize (KB)' ($apps.EstimatedSize -gt 0) "$($apps.EstimatedSize)"
        Test-Check 'Apps: NoModify' ($apps.NoModify -eq 1)
        Test-Check 'Apps: DisplayVersion, Publisher' ($apps.DisplayVersion -and $apps.Publisher) "$($apps.DisplayVersion) / $($apps.Publisher)"
    }
    # What Settings > Apps lists (the Uninstall key read through PowerShell's package provider when available).
    $pkg = Get-Package -Name 'OmniCodec' -ProviderName Programs -ErrorAction SilentlyContinue
    Write-Log "Get-Package Programs: $(if ($pkg) { "$($pkg.Name) $($pkg.Version)" } else { 'not listed / provider missing' })"
    $r = Invoke-Json $omnicodec @('runtime', 'install', '--from', 'C:\OmniCodec\package')
    Test-Check 'runtime install again: nothing copied' ($r.Code -eq 0 -and @($r.Doc.files.copied).Count -eq 0) "$(@($r.Doc.files.copied) -join ', ')"

    $samples = @(Get-ChildItem 'C:\OmniCodec\input\samples' -File)
    Test-Check 'samples present' ($samples.Count -gt 0) "$($samples.Count) files"
    $first = $samples | Select-Object -First 1
    $r = Invoke-Tool $omniprobe @($first.FullName)
    Test-Check 'before install: Windows has no decoder' ($r.Code -ne 0) $first.Name

    # Plain TIFF files written by WIC itself: the TIFF-based RAW decoders register the TIFF header
    # patterns, so a TIFF must still go to Windows' TIFF decoder (our QueryCapability refuses it).
    $tiffDir = Join-Path $env:TEMP 'omnicodec-tiff'
    New-Item -ItemType Directory -Force $tiffDir | Out-Null
    Add-Type -AssemblyName PresentationCore
    $tiffKinds = @(
        @{ name = 'plain_none.tif'; compression = 'None'; format = 'Bgr24' },
        @{ name = 'plain_lzw.tiff'; compression = 'Lzw'; format = 'Bgra32' },
        @{ name = 'plain_rgb48.tif'; compression = 'Zip'; format = 'Rgb48' }
    )
    foreach ($k in $tiffKinds) {
        $fmt = [System.Windows.Media.PixelFormats]::($k.format)
        $stride = [int][math]::Floor((16 * $fmt.BitsPerPixel + 7) / 8)
        $pixels = New-Object byte[] ($stride * 12)
        for ($i = 0; $i -lt $pixels.Length; $i++) { $pixels[$i] = [byte](($i * 37) % 256) }
        $bmp = [System.Windows.Media.Imaging.BitmapSource]::Create(16, 12, 96, 96, $fmt, $null, $pixels, $stride)
        $enc = New-Object System.Windows.Media.Imaging.TiffBitmapEncoder
        $enc.Compression = [System.Windows.Media.Imaging.TiffCompressOption]::($k.compression)
        $enc.Frames.Add([System.Windows.Media.Imaging.BitmapFrame]::Create($bmp))
        $fs = [System.IO.File]::Create((Join-Path $tiffDir $k.name))
        try { $enc.Save($fs) } finally { $fs.Dispose() }
    }

    # Windows formats must keep their Windows decoder after installation (never steal a format).
    $windowsSamples = @(
        (Get-ChildItem $tiffDir -File)
        (Get-ChildItem 'C:\Windows\Cursors' -Filter *.cur -ErrorAction SilentlyContinue | Select-Object -First 3)
        (Get-ChildItem 'C:\Windows\Cursors' -Filter *.ani -ErrorAction SilentlyContinue | Select-Object -First 1)
        (Get-ChildItem 'C:\Windows\Web' -Recurse -Include *.jpg -ErrorAction SilentlyContinue | Select-Object -First 2)
        (Get-ChildItem 'C:\Windows\ImmersiveControlPanel' -Recurse -Include *.png -ErrorAction SilentlyContinue | Select-Object -First 3)
        (Get-ChildItem 'C:\Windows\System32' -Recurse -Depth 2 -Include *.ico, *.bmp, *.gif -ErrorAction SilentlyContinue | Select-Object -First 6)
    ) | Where-Object { $_ }
    $windowsDecoder = @{}
    foreach ($w in $windowsSamples) {
        $r = Invoke-Tool $omniprobe @($w.FullName)
        $windowsDecoder[$w.FullName] = if ($r.Output -match 'decoder\s*:\s*(.+)') { $Matches[1].Trim() } else { "exit $($r.Code)" }
    }
    Test-Check 'Windows samples found' ($windowsSamples.Count -ge 5) "$($windowsSamples.Count) files"

    # img_web samples: which decoder Windows uses before we install anything.
    $webSamples = @(Get-ChildItem 'C:\OmniCodec\input\web' -File -ErrorAction SilentlyContinue)
    $webBefore = @{}
    foreach ($w in $webSamples) {
        $r = Invoke-Tool $omniprobe @($w.FullName)
        $webBefore[$w.Name] = if ($r.Code -eq 0 -and $r.Output -match 'decoder\s*:\s*(.+)') { $Matches[1].Trim() } else { '' }
    }
    $webExtTaken = @{}
    $webExtList = @($webSamples | ForEach-Object Extension | Sort-Object -Unique)
    foreach ($e in $webExtList) {
        $webExtTaken[$e] = @($webSamples | Where-Object { $_.Extension -eq $e -and $webBefore[$_.Name] }).Count -gt 0
        Write-Log "before install: $e decoded by Windows: $($webExtTaken[$e])"
    }

    $r = Invoke-Json $omnicodec @('install')
    Test-Check 'omnicodec install' ($r.Code -eq 0 -and $r.Doc.ok -eq $true -and @($r.Doc.changed).Count -gt 0) "$(@($r.Doc.changed).Count) extensions"
    Test-Check 'install.json written' (Test-Path (Join-Path $dir 'install.json'))
    $r = Invoke-Tool $omnicodec @('doctor')
    Test-Check 'doctor after install' ($r.Code -eq 0 -and $r.Output -match 'doctor: OK')
    $r = Invoke-Json $omnicodec @('doctor')
    Test-Check 'doctor --json ok' ($r.Code -eq 0 -and $r.Doc.ok -eq $true) "$(@($r.Doc.issues | Where-Object severity -ne 'info' | ForEach-Object message) -join '; ')"
    $installed = Get-Content (Join-Path $dir 'install.json') -Raw | ConvertFrom-Json
    $badDll = @($installed.modules | Where-Object { -not $_.dll.StartsWith($dir) })
    Test-Check 'registered DLLs are in Program Files' ($badDll.Count -eq 0) "$(@($badDll | ForEach-Object dll) -join ', ')"

    foreach ($s in $samples) {
        $png = Join-Path $results "png\$($s.Name).png"
        $r = Invoke-Tool $omniprobe @($s.FullName, '--out', $png)
        $decoder = if ($r.Output -match 'decoder\s*:\s*(.+)') { $Matches[1].Trim() } else { '?' }
        Test-Check "WIC decodes $($s.Name)" ($r.Code -eq 0 -and $decoder -match 'OmniCodec') $decoder
    }

    foreach ($w in $windowsSamples) {
        $r = Invoke-Tool $omniprobe @($w.FullName)
        $now = if ($r.Output -match 'decoder\s*:\s*(.+)') { $Matches[1].Trim() } else { "exit $($r.Code)" }
        Test-Check "Windows keeps $($w.Name)" ($now -eq $windowsDecoder[$w.FullName]) "$now"
    }

    # status --json: wic_choice through the samples (same mechanism as omniprobe's system mode).
    $statusSamples = Join-Path $env:TEMP 'omnicodec-status-samples'
    New-Item -ItemType Directory -Force $statusSamples | Out-Null
    @($samples) + @(Get-ChildItem 'C:\OmniCodec\input\web' -File -ErrorAction SilentlyContinue) | Copy-Item -Destination $statusSamples -Force
    $r = Invoke-Json $omnicodec @('status', '--samples', $statusSamples)
    $s = $r.Doc
    Test-Check 'status --json' ($r.Code -eq 0 -and $s.schema -eq 1 -and $s.runtime.installed -eq $true -and $s.runtime.path -eq $dir) "$($s.runtime.path)"
    Test-Check 'status: icons' ($s.icons.enabled -eq $false)
    $extsJson = @($s.modules | ForEach-Object { $_.formats } | ForEach-Object { $_.extensions })
    $legacyChoice = @($extsJson | Where-Object { $_.selected -and $_.wic_choice_sample -and $_.ext -in '.tga', '.pcx', '.pbm', '.pgm', '.ppm', '.pam', '.xpm' })
    Test-Check 'status: wic_choice is OmniCodec for selected legacy extensions' ($legacyChoice.Count -gt 0 -and @($legacyChoice | Where-Object { $_.wic_choice -notmatch 'OmniCodec' }).Count -eq 0) "$(@($legacyChoice | ForEach-Object { "$($_.ext)=$($_.wic_choice)" }) -join ' ')"
    foreach ($e in $extsJson | Where-Object { $_.wic_choice_sample }) { Write-Log "status $($e.ext): selected=$($e.selected) default=$($e.default) windows=$($e.windows_decoder) wic=$($e.wic_choice)" }

    # img_web, default selection: an extension Windows decodes is left to Windows; the others are ours.
    $state = Get-Content (Join-Path $dir 'install.json') -Raw | ConvertFrom-Json
    $webExts = @($state.modules | Where-Object { $_.id -in 'web', 'heif', 'raw' } | ForEach-Object { $_.extensions })
    # Formats declared replace_windows (formats.toml) are ours even when Windows has a decoder.
    $replaceExts = @($targets.replace)
    foreach ($e in $webExtList) {
        $expected = ($replaceExts -contains $e) -or -not $webExtTaken[$e]
        Test-Check "default selection of $e" (($webExts -contains $e) -eq $expected) "selected: $($webExts -contains $e), Windows decoder: $($webExtTaken[$e]), replace: $($replaceExts -contains $e)"
    }
    foreach ($w in $webSamples) {
        $r = Invoke-Tool $omniprobe @($w.FullName)
        $now = if ($r.Code -eq 0 -and $r.Output -match 'decoder\s*:\s*(.+)') { $Matches[1].Trim() } else { '' }
        $want = if ($webBefore[$w.Name] -and $replaceExts -notcontains $w.Extension.ToLower()) { $webBefore[$w.Name] } else { 'OmniCodec' }
        Test-Check "default: $($w.Name)" ($now -match [regex]::Escape($want)) "decoder: $now"
    }

    if (-not $KeepInstalled -and $webSamples) {
        # img_web forced over the Windows decoders: record which one WIC picks (arbitration).
        $r = Invoke-Tool $omnicodec @('install', '--modules', 'web', '--ext', '+.webp,+.jxl')
        Test-Check 'forced install of .webp .jxl' ($r.Code -eq 0)
        $r = Invoke-Tool $omnicodec @('doctor')
        Test-Check 'doctor after forced install' ($r.Code -eq 0 -and $r.Output -match 'doctor: OK')
        foreach ($w in $webSamples) {
            $png = Join-Path $results "png\forced-$($w.Name).png"
            $r = Invoke-Tool $omniprobe @($w.FullName, '--out', $png)
            $now = if ($r.Output -match 'decoder\s*:\s*(.+)') { $Matches[1].Trim() } else { '?' }
            Test-Check "forced: $($w.Name) decoded" ($r.Code -eq 0) "WIC picks: $now"
        }
        $r = Invoke-Tool $omnicodec @('install', '--modules', 'web', '--ext', '-.webp,-.jxl')
        Test-Check 'forced extensions removed' ($r.Code -eq 0)
        foreach ($w in $webSamples) {
            $r = Invoke-Tool $omniprobe @($w.FullName)
            $now = if ($r.Code -eq 0 -and $r.Output -match 'decoder\s*:\s*(.+)') { $Matches[1].Trim() } else { '' }
            if ($w.Extension -notin '.webp', '.jxl') {
                # Not touched by the forced install: still the default selection.
                $want = if ($webBefore[$w.Name] -and $replaceExts -notcontains $w.Extension.ToLower()) { [regex]::Escape($webBefore[$w.Name]) } else { 'OmniCodec' }
                Test-Check "back to default: $($w.Name)" ($now -match $want) "decoder: $now"
            } else {
                $want = if ($webBefore[$w.Name]) { $webBefore[$w.Name] } else { '' }
                Test-Check "back to default: $($w.Name)" ($now -eq $want) "decoder: $now"
            }
        }
    }

    if ($KeepInstalled) {
        Write-Log 'KeepInstalled: codecs left installed for the manual check (docs/MANUAL_TESTS.md)'
        return
    }

    # DllUnregisterServer / DllRegisterServer use the same install.json; each DLL handles its
    # own module, so every module DLL is unregistered before comparing.
    $moduleDlls = @(Get-ChildItem (Join-Path $dir 'modules') -Filter 'img_*.dll' | ForEach-Object FullName)
    foreach ($m in $moduleDlls) {
        $p = Start-Process regsvr32.exe -ArgumentList '/s', '/u', "`"$m`"" -Wait -PassThru
        Test-Check "regsvr32 /u $(Split-Path $m -Leaf)" ($p.ExitCode -eq 0) "exit $($p.ExitCode)"
    }
    $mid = Get-Snapshot $exts $clsids
    Test-Check 'registry restored after regsvr32 /u' ($mid -eq $before)
    foreach ($m in $moduleDlls) {
        $p = Start-Process regsvr32.exe -ArgumentList '/s', "`"$m`"" -Wait -PassThru
        Test-Check "regsvr32 $(Split-Path $m -Leaf)" ($p.ExitCode -eq 0) "exit $($p.ExitCode)"
    }
    $r = Invoke-Tool $omnicodec @('doctor')
    Test-Check 'doctor after regsvr32' ($r.Code -eq 0 -and $r.Output -match 'doctor: OK')

    # What Settings > Apps runs, without --elevate (already elevated here).
    $r = Invoke-Json $omnicodec @('uninstall', '--all')
    Test-Check 'omnicodec uninstall --all' ($r.Code -eq 0 -and $r.Doc.ok -eq $true -and $r.Doc.runtime_removed -eq $true) $r.Doc.message
    $after = Get-Snapshot $exts $clsids
    Set-Content (Join-Path $results 'snapshot-after.txt') $after -Encoding UTF8
    Test-Check 'registry identical after uninstall' ($after -eq $before)
    Test-Check 'Apps entry removed' (-not (Test-Path $appsKey))
    Test-Check 'install.json removed' (-not (Test-Path (Join-Path $dir 'install.json')))
    $deadline = (Get-Date).AddSeconds(30)
    while ((Test-Path $dir) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
    $leftFiles = @(Get-ChildItem $dir -Recurse -Force -ErrorAction SilentlyContinue | ForEach-Object FullName)
    Test-Check 'runtime folder removed' (-not (Test-Path $dir)) "reboot_required=$($r.Doc.reboot_required) left: $($leftFiles -join ', ')"
    $r = Invoke-Tool 'C:\OmniCodec\package\tools\omniprobe.exe' @($first.FullName)
    Test-Check 'after uninstall: decoder gone' ($r.Code -ne 0) $first.Name
}
catch {
    Test-Check 'script' $false $_.ToString()
}
finally {
    $failed = @($checks | Where-Object { -not $_.ok }).Count
    @{ checks = $checks; failed = $failed } | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $results 'result.json') -Encoding UTF8
    Write-Log "done: $failed failure(s)"
    Set-Content (Join-Path $results 'done') "$failed" -Encoding ASCII
}
