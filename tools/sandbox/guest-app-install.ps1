<#
.SYNOPSIS
    Guest side of test-app-install.ps1: silent install of the single WICKit.exe in Installer then Portable
    mode, checks, start of the installed app, uninstall --all. Runs in the signed-in sandbox session.
    Writes C:\WICKit\results\log.txt, result.json, then the file "done".
#>
$ErrorActionPreference = 'Continue'
$results = 'C:\WICKit\results'
$log = Join-Path $results 'log.txt'
$checks = [System.Collections.Generic.List[object]]::new()
function Say([string]$m) { Add-Content -Path $log -Value "$(Get-Date -Format HH:mm:ss) $m" }
# Diagnostic: what AssocQueryStringW(ASSOCSTR_DEFAULTICON) answers, with ASSOCF_NONE and ASSOCF_INIT_IGNOREUNKNOWN.
Add-Type -Namespace Diag -Name Assoc -MemberDefinition @'
[DllImport("shlwapi.dll", CharSet = CharSet.Unicode)]
public static extern int AssocQueryStringW(int flags, int str, string assoc, string extra, System.Text.StringBuilder outBuf, ref int size);
'@
function Write-IconDiag([string]$when) {
    foreach ($e in '.tga', '.icb', '.xpm', '.pcx') {
        foreach ($f in 0, 0x400) {
            $sb = New-Object System.Text.StringBuilder 1024; $n = 1024
            $hr = [Diag.Assoc]::AssocQueryStringW($f, 15, $e, $null, $sb, [ref]$n)
            Say ("icondiag {0} {1} flags=0x{2:x} hr=0x{3:x8} icon='{4}'" -f $when, $e, $f, $hr, $sb.ToString())
        }
        $k = Get-Item "Registry::HKEY_CLASSES_ROOT\$e" -ErrorAction SilentlyContinue
        if ($k) { Say ("icondiag {0} {1} HKCR default='{2}' perceived='{3}' subkeys={4}" -f $when, $e, $k.GetValue(''), $k.GetValue('PerceivedType'), (($k.GetSubKeyNames()) -join ',')) }
        else { Say "icondiag $when $e no HKCR key" }
    }
}

# Value names of HKCR\<ext>\OpenWithProgids; empty when the key does not exist (it is deleted with its last value).
function Get-OpenWithNames([string]$ext) {
    $k = Get-Item "Registry::HKEY_CLASSES_ROOT\$ext\OpenWithProgids" -ErrorAction SilentlyContinue
    if ($k) { @($k.GetValueNames()) } else { @() }
}

function Check([string]$name, [bool]$ok, [string]$detail = '') {
    $checks.Add([ordered]@{ name = $name; ok = $ok; detail = $detail })
    Say "$(if ($ok) { 'OK    ' } else { 'FAILED' }) $name $detail"
}

$pf = Join-Path $env:ProgramFiles 'WICKit'
$lnk = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\WICKit.lnk'
$apps = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\WICKit'
$downloads = Join-Path $env:USERPROFILE 'Downloads'
New-Item -ItemType Directory -Force $downloads | Out-Null
$exe = Join-Path $downloads 'WICKit.exe'
Copy-Item 'C:\WICKit\app\WICKit.exe' $exe -Force

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
Say "user $($id.Name), elevated: $(([Security.Principal.WindowsPrincipal]$id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator))"

function Invoke-App([string[]]$arguments, [int]$timeout = 240) {
    $p = Start-Process $exe -ArgumentList $arguments -PassThru
    if (-not $p.WaitForExit($timeout * 1000)) { $p.Kill(); return 'timeout' }
    return $p.ExitCode
}
function Get-Status {
    $cli = Join-Path $pf 'tools\wickit.exe'
    if (-not (Test-Path $cli)) { return $null }
    try { & $cli status --json 2>$null | Out-String | ConvertFrom-Json } catch { $null }
}
function Uninstall-All([string]$label) {
    $cli = Join-Path $pf 'tools\wickit.exe'
    $out = & $cli uninstall --all --json 2>&1 | Out-String
    Set-Content (Join-Path $results "uninstall-$label.json") $out
    $deadline = (Get-Date).AddSeconds(30)
    while ((Test-Path $pf) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
    # A DLL still loaded by Explorer or dllhost (thumbnails, properties, the Convert verb) cannot be deleted until
    # those processes end: the CLI then schedules it with MoveFileEx(MOVEFILE_DELAY_UNTIL_REBOOT) and lists it in
    # files.pending_reboot. What is left must be exactly what the report says is deleted at reboot.
    $left = @(if (Test-Path $pf) { Get-ChildItem $pf -Recurse -File -Force | ForEach-Object FullName })
    $report = $null; $m = [regex]::Match($out, '(?m)^\{'); $brace = if ($m.Success) { $m.Index } else { -1 }; if ($brace -ge 0) { try { $report = $out.Substring($brace) | ConvertFrom-Json } catch { } }
    $pending = @(if ($report) { $report.files.pending_reboot })
    $notPending = @($left | Where-Object { $_ -notin $pending })
    Check "$label uninstall: runtime folder gone or every file left is deleted at reboot" ($report -and $notPending.Count -eq 0) "left=$($left.Count) not-scheduled=$($notPending -join ',')"
    Check "$label uninstall: Apps entry gone" (-not (Test-Path $apps))
    Check "$label uninstall: no shortcut" (-not (Test-Path $lnk))
    Check "$label uninstall: no WICKit ProgID left" (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\WICKit.tga'))
    Check "$label uninstall: no Open with ProgID left" (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\WICKit.Image'))
    Check "$label uninstall: no Open with value left on .tga" ((Get-OpenWithNames '.tga') -notcontains 'WICKit.Image')
    Check "$label uninstall: no context menu verb left" (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\SystemFileAssociations\.tga\shell\WICKit.ConvertPng'))
    Check "$label uninstall: no details lists left on .tga" (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\SystemFileAssociations\.tga') -or -not (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\SystemFileAssociations\.tga').FullDetails)
}

try {
    Write-IconDiag 'fresh'
    # 1. Bad arguments: exit code 2, nothing installed.
    $code = Invoke-App @('--install', '--silent', '--frob') 60
    Check 'bad arguments: exit 2' ($code -eq 2) "exit=$code"
    Check 'bad arguments: nothing installed' (-not (Test-Path $pf))

    # 1b. First launch with nothing installed: the welcome wizard replaces the interface (docs/INSTALLER.md 10.7).
    Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
    $first = Start-Process $exe -PassThru
    $deadline = (Get-Date).AddSeconds(60); $seen = $false
    do {
        Start-Sleep -Seconds 1; $first.Refresh()
        if ($first.MainWindowHandle -ne 0) {
            $w = [System.Windows.Automation.AutomationElement]::FromHandle($first.MainWindowHandle)
            # By AutomationId: the title is translated (the Sandbox runs in the Windows language, often English).
            $c = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty, 'WelcomeTitle')
            $seen = $null -ne $w.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $c)
        }
    } until ($seen -or $first.HasExited -or (Get-Date) -gt $deadline)
    Check 'first launch: welcome wizard shown before the interface' $seen
    if (-not $first.HasExited) { $first.CloseMainWindow() | Out-Null; if (-not $first.WaitForExit(10000)) { $first.Kill() } }
    Check 'first launch: nothing installed by the wizard screens' (-not (Test-Path $pf))

    # 2. Silent Installer mode.
    $tgaDefaultBefore = (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\.tga' -ErrorAction SilentlyContinue).'(default)'
    $code = Invoke-App @('--install', '--silent', '--modules', 'legacy')
    Check 'installer silent: exit 0' ($code -eq 0) "exit=$code"
    Check 'installer: app copied' (Test-Path (Join-Path $pf 'WICKit.exe'))
    Check 'installer: CLI copied' (Test-Path (Join-Path $pf 'tools\wickit.exe'))
    Check 'installer: legacy module copied' (Test-Path (Join-Path $pf 'modules\img_legacy.dll'))
    Check 'installer: Start menu shortcut' (Test-Path $lnk)
    if (Test-Path $lnk) {
        $target = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk).TargetPath
        Check 'installer: shortcut target' ($target -eq (Join-Path $pf 'WICKit.exe')) $target
    }
    $icon = (Get-ItemProperty $apps -ErrorAction SilentlyContinue).DisplayIcon
    Check 'installer: Apps DisplayIcon is the app' ($icon -eq "$(Join-Path $pf 'WICKit.exe'),0") "$icon"
    $s = Get-Status
    Check 'installer: status mode' ($s -and $s.runtime.mode -eq 'installer') "$($s.runtime.mode)"
    # One version for the whole project: exe, CLI and install.json agree (no "older/newer" message for the same build).
    $exeVersion = (Get-Item $exe).VersionInfo.ProductVersion.Split('+')[0]
    $installJson = Get-Content (Join-Path $pf 'install.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
    Check 'versions: runtime version = exe version' ($s -and $s.runtime.version -eq $exeVersion) "runtime=$($s.runtime.version) exe=$exeVersion"
    Check 'versions: CLI version = runtime version' ($s -and $s.version -eq $s.runtime.version) "cli=$($s.version)"
    Check 'versions: no update offered for the same build' ($s -and -not $s.runtime.update_available) ''
    Check 'versions: install.json records the version' ($installJson -and "$($installJson.runtime.version)" -eq $exeVersion) "$($installJson.runtime.version)"
    $legacy = $s.modules | Where-Object id -eq 'legacy'
    Check 'installer: legacy registered' ($legacy -and $legacy.installed) ''
    Check 'installer: .tga registered' ((Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\.tga' -ErrorAction SilentlyContinue) -ne $null)

    # 3. The installed app starts (window shown) and finds its runtime.
    if (-not (Test-Path (Join-Path $pf 'WICKit.exe'))) { throw 'installed app missing: later checks skipped' }
    $app = Start-Process (Join-Path $pf 'WICKit.exe') -PassThru
    $deadline = (Get-Date).AddSeconds(45)
    do { Start-Sleep -Milliseconds 500; $app.Refresh() } until ($app.MainWindowHandle -ne 0 -or $app.HasExited -or (Get-Date) -gt $deadline)
    Check 'installed app: window shown' ($app.MainWindowHandle -ne 0) "title=$($app.MainWindowTitle)"
    if (-not $app.HasExited) { $app.CloseMainWindow() | Out-Null; if (-not $app.WaitForExit(10000)) { $app.Kill() } }

    # 3a. "Open with" (docs/WINDOWS_INTEGRATION.md 6.7): registered by default in Installer mode, on image extensions only,
    # without touching the default program. The command is run the way Explorer runs it.
    $progKey = 'Registry::HKEY_CLASSES_ROOT\WICKit.Image'
    $owCmd = (Get-ItemProperty "$progKey\shell\open\command" -ErrorAction SilentlyContinue).'(default)'
    Check 'open with: ProgID command runs the installed app with the file' ($owCmd -eq ('"' + (Join-Path $pf 'WICKit.exe') + '" "%1"')) "$owCmd"
    # No DefaultIcon on the ProgID: it would make Windows report an icon for the extension and the icon pack skip it.
    Check 'open with: ProgID has no DefaultIcon' (-not (Test-Path "$progKey\DefaultIcon"))
    foreach ($e in '.tga', '.icb', '.pcx', '.xpm') {
        $names = Get-OpenWithNames $e
        Check "open with: $e lists WICKit.Image" ($names -contains 'WICKit.Image') ($names -join ',')
    }
    $tgaDefaultNow = (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\.tga' -ErrorAction SilentlyContinue).'(default)'
    Check 'open with: the default program of .tga did not change' ($tgaDefaultNow -eq $tgaDefaultBefore) "before='$tgaDefaultBefore' now='$tgaDefaultNow'"
    Check 'open with: no UserChoice written for .tga' (-not (Test-Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.tga\UserChoice'))
    $s = Get-Status
    Check 'open with: status open_with enabled and available' ($s -and $s.open_with.enabled -and $s.open_with.available) "$($s.open_with.enabled)/$($s.open_with.available)"
    $viewerDll = Join-Path $env:ProgramFiles 'Windows Photo Viewer\PhotoViewer.dll'
    $bmpFile = Join-Path $env:TEMP 'open with sample.bmp'
    $bw = 4; $bh = 3; $brow = ($bw * 3 + 3) -band (-bnot 3); $bpix = New-Object byte[] ($brow * $bh)
    $bhdr = New-Object byte[] 54; $bhdr[0] = 66; $bhdr[1] = 77
    [BitConverter]::GetBytes([int](54 + $bpix.Length)).CopyTo($bhdr, 2); [BitConverter]::GetBytes(54).CopyTo($bhdr, 10)
    [BitConverter]::GetBytes(40).CopyTo($bhdr, 14); [BitConverter]::GetBytes($bw).CopyTo($bhdr, 18); [BitConverter]::GetBytes($bh).CopyTo($bhdr, 22)
    $bhdr[26] = 1; $bhdr[28] = 24; [BitConverter]::GetBytes([int]$bpix.Length).CopyTo($bhdr, 34)
    [IO.File]::WriteAllBytes($bmpFile, $bhdr + $bpix)
    if ($owCmd) {
        # The command Explorer runs is `"<exe>" "<file>"`: run it directly. The app's contract: it starts the viewer
        # (rundll32) and exits 0 without a window; 1 means it could not (a message window was shown instead).
        $beforeIds = @(Get-Process | ForEach-Object Id)
        $owRun = Start-Process (Join-Path $pf 'WICKit.exe') -ArgumentList "`"$bmpFile`"" -PassThru
        $exited = $owRun.WaitForExit(30000)
        $owExit = if ($exited) { $owRun.ExitCode } else { 'timeout' }
        $window = (-not $exited) -and ($owRun.MainWindowHandle -ne 0)
        if (-not $exited) { Stop-Process -Id $owRun.Id -Force -ErrorAction SilentlyContinue }
        Start-Sleep -Seconds 2
        $viewer = @(Get-Process rundll32 -ErrorAction SilentlyContinue | Where-Object { $_.Id -notin $beforeIds })
        Say "open with: app exit=$owExit viewer dll present=$(Test-Path $viewerDll) rundll32 still running=$($viewer.Count)"
        if (Test-Path $viewerDll) {
            Check 'open with: the app starts the Photo Viewer and exits 0 without staying open' ($owExit -eq 0) "exit=$owExit"
        } else {
            Check 'open with: viewer absent: the app reports it (message window, exit 1) instead of failing silently' ($owExit -eq 'timeout' -and $window -or $owExit -eq 1) "exit=$owExit window=$window (PhotoViewer.dll absent)"
        }
        $viewer | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
    }
    # uninstall --open-with / install --open-with: removed then back, the default program untouched.
    $cliOw = Join-Path $pf 'tools\wickit.exe'
    & $cliOw uninstall --open-with --json 2>$null | Out-Null
    $namesAfter = Get-OpenWithNames '.tga'
    Check 'open with: uninstall --open-with removes the ProgID and the values' (-not (Test-Path $progKey) -and $namesAfter -notcontains 'WICKit.Image')
    Check 'open with: modules stay after uninstall --open-with' ((Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\.tga' -ErrorAction SilentlyContinue).'Content Type' -ne $null)
    & $cliOw install --open-with --json 2>$null | Out-Null
    Check 'open with: install --open-with puts it back' ((Test-Path $progKey) -and ((Get-OpenWithNames '.tga') -contains 'WICKit.Image'))

    Write-IconDiag 'after-install'
    # 3b. Icon pack (WINDOWS_INTEGRATION 6.4): .tga has no icon on a fresh Windows, so ours is registered.
    $cli = Join-Path $pf 'tools\wickit.exe'
    $icons = & $cli install --icons --json 2>$null | Out-String
    Set-Content (Join-Path $results 'icons-install.json') $icons
    $iconsDoc = $null; try { $iconsDoc = $icons | ConvertFrom-Json } catch { }
    Check 'icons: install --icons ok' ($iconsDoc -and $iconsDoc.ok) "$($iconsDoc.message)"
    $progId = (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\.tga' -ErrorAction SilentlyContinue).'(default)'
    Check 'icons: .tga uses the WICKit ProgID' ($progId -eq 'WICKit.tga') "$progId"
    $iconValue = (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\WICKit.tga\DefaultIcon' -ErrorAction SilentlyContinue).'(default)'
    $iconFile = if ($iconValue) { ($iconValue -split ',')[0].Trim('"') } else { '' }
    Check 'icons: DefaultIcon points to a shipped .ico' ($iconFile -and (Test-Path $iconFile) -and $iconFile.StartsWith($pf)) "$iconValue"
    $s = Get-Status
    Check 'icons: status icons.enabled' ($s -and $s.icons.enabled) ''

    # 3c. Context menu (WINDOWS_INTEGRATION 6.5): Convert to PNG / JPEG verbs on the extensions, run like Explorer
    # does. The converted file is a PNG made from a BMP (Windows decodes it), so no WICKit decoder is needed.
    $menu = & $cli install --context-menu --json 2>$null | Out-String
    Set-Content (Join-Path $results 'menu-install.json') $menu
    $menuDoc = $null; try { $menuDoc = $menu | ConvertFrom-Json } catch { }
    Check 'menu: install --context-menu ok' ($menuDoc -and $menuDoc.ok) "$($menuDoc.message)"
    $png = Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\SystemFileAssociations\.tga\shell\WICKit.ConvertPng\command' -ErrorAction SilentlyContinue
    $jpg = Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\SystemFileAssociations\.tga\shell\WICKit.ConvertJpeg\command' -ErrorAction SilentlyContinue
    Check 'menu: .tga has the PNG and JPEG verbs' ($png -and $jpg) ''
    Check 'menu: the verbs run the installed converter' ($png -and $png.'(default)'.StartsWith('"' + (Join-Path $pf 'tools\wickitconvert.exe') + '"')) "$($png.'(default)')"
    Check 'menu: converter installed' (Test-Path (Join-Path $pf 'tools\wickitconvert.exe'))
    $sample = Join-Path $env:TEMP 'menu-sample.bmp'
    $w = 4; $h = 3; $row = ($w * 3 + 3) -band (-bnot 3); $pix = New-Object byte[] ($row * $h)
    for ($i = 0; $i -lt $pix.Length; $i++) { $pix[$i] = ($i * 7) % 256 }
    $hdr = New-Object byte[] 54; $hdr[0] = 66; $hdr[1] = 77
    [BitConverter]::GetBytes([int](54 + $pix.Length)).CopyTo($hdr, 2); [BitConverter]::GetBytes(54).CopyTo($hdr, 10)
    [BitConverter]::GetBytes(40).CopyTo($hdr, 14); [BitConverter]::GetBytes($w).CopyTo($hdr, 18); [BitConverter]::GetBytes($h).CopyTo($hdr, 22)
    $hdr[26] = 1; $hdr[28] = 24; [BitConverter]::GetBytes([int]$pix.Length).CopyTo($hdr, 34)
    [IO.File]::WriteAllBytes($sample, $hdr + $pix)
    if ($png) {
        $cmd = $png.'(default)'.Replace('%1', $sample)
        $p = Start-Process cmd.exe -ArgumentList '/c', "`"$cmd`"" -PassThru -Wait -WindowStyle Hidden
        Check 'menu: the PNG verb converts a file' (Test-Path (Join-Path $env:TEMP 'menu-sample.png')) "exit=$($p.ExitCode)"
    }
    # 3c2. Properties (docs/WINDOWS_INTEGRATION.md 6.6): Windows' photo property handler reads our decoder; the details
    # lists are registered. A 5x3 24-bit TGA: dimensions and bit depth come out of the Shell property system.
    $tgaFile = Join-Path $env:TEMP 'props-sample.tga'
    $tw = 5; $th = 3; $tpix = New-Object byte[] ($tw * $th * 3)
    for ($i = 0; $i -lt $tpix.Length; $i++) { $tpix[$i] = ($i * 11) % 256 }
    $thdr = New-Object byte[] 18; $thdr[2] = 2; $thdr[12] = $tw; $thdr[14] = $th; $thdr[16] = 24; $thdr[17] = 0x20
    [IO.File]::WriteAllBytes($tgaFile, $thdr + $tpix)
    $fullDetails = (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\SystemFileAssociations\.tga' -ErrorAction SilentlyContinue).FullDetails
    Check 'props: .tga FullDetails registered' ($fullDetails -and $fullDetails -like 'prop:*System.Image.Dimensions*System.Photo.CameraModel*') "$fullDetails"
    foreach ($n in 'PreviewDetails', 'InfoTip', 'ExtendedTileInfo') {
        Check "props: .tga $n registered" ([bool](Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\SystemFileAssociations\.tga' -ErrorAction SilentlyContinue).$n) ''
    }
    $propsJson = & $cli props $tgaFile --json 2>$null | Out-String
    Set-Content (Join-Path $results 'props-tga.json') $propsJson
    $propsDoc = $null; try { $propsDoc = $propsJson | ConvertFrom-Json } catch { }
    $pp = if ($propsDoc -and $propsDoc.files) { $propsDoc.files[0].properties } else { $null }
    Check 'props: Shell property store: width 5' ($pp -and $pp.'System.Image.HorizontalSize'.value -eq '5') "$($pp.'System.Image.HorizontalSize'.value)"
    Check 'props: Shell property store: height 3' ($pp -and $pp.'System.Image.VerticalSize'.value -eq '3') "$($pp.'System.Image.VerticalSize'.value)"
    Check 'props: Shell property store: bit depth 32 (decoders output 32bppBGRA, see PROGRESS)' ($pp -and $pp.'System.Image.BitDepth'.value -eq '32') "$($pp.'System.Image.BitDepth'.value)"
    Check 'props: Shell property store: dimensions text' ($pp -and $pp.'System.Image.Dimensions'.present) "$($pp.'System.Image.Dimensions'.display)"
    # The same through the Details columns Explorer shows (Shell.Application), by column title.
    try {
        $folder = (New-Object -ComObject Shell.Application).Namespace((Split-Path $tgaFile))
        $item = $folder.ParseName((Split-Path $tgaFile -Leaf))
        $cols = @{}; for ($c = 0; $c -lt 400; $c++) { $t = $folder.GetDetailsOf($null, $c); if ($t) { $cols[$t] = $c } }
        $dimCol = if ($cols.ContainsKey('Dimensions')) { $cols['Dimensions'] } else { -1 }
        $dims = if ($dimCol -ge 0) { $folder.GetDetailsOf($item, $dimCol) } else { '' }
        Check 'props: Explorer Dimensions column shows 5 x 3' ($dims -match '5' -and $dims -match '3') "'$dims'"
    } catch { Check 'props: Explorer Dimensions column' $false $_.Exception.Message }
    # Lossless rotation: orientation value only, on a TIFF-structured sample (no decoder needed).
    $nef = Join-Path $env:TEMP 'rotate-sample.nef'
    $tiff = [byte[]](0x49,0x49,0x2A,0,8,0,0,0, 1,0, 0x12,1, 3,0, 1,0,0,0, 1,0,0,0, 0,0,0,0, 1,2,3,4,5,6,7,8)
    [IO.File]::WriteAllBytes($nef, $tiff)
    $rot = & $cli rotate $nef --right --json 2>$null | Out-String
    $rotDoc = $null; try { $rotDoc = $rot | ConvertFrom-Json } catch { }
    $after = [IO.File]::ReadAllBytes($nef)
    Check 'rotate: --right ok, orientation 1 -> 6' ($rotDoc -and $rotDoc.ok -and $rotDoc.rotated[0].orientation_after -eq 6) "$($rotDoc.message)"
    Check 'rotate: only the orientation bytes changed' ($after.Length -eq $tiff.Length -and $after[18] -eq 6 -and $after[19] -eq 0 -and (Compare-Object $tiff[20..($tiff.Length-1)] $after[20..($after.Length-1)]) -eq $null) ''
    Check 'rotate: no temporary file left' (-not (Get-ChildItem $env:TEMP -Filter 'rotate-sample.nef.wickitrot-*' -ErrorAction SilentlyContinue))
    # 3d. --replace-icons: .tga gets a program's icon first (as a program would register it), then ours replaces it
    # and uninstall --icons gives it back exactly.
    # Step 3b already gave .pcx our own icon: take the pack off first, so the fake program below owns .pcx.
    & $cli uninstall --icons --json 2>$null | Out-Null
    $fake = 'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Classes\WICKitSandboxTest.pcx'
    $pcx = 'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Classes\.pcx'
    $pcxBefore = (Get-ItemProperty $pcx -ErrorAction SilentlyContinue).'(default)'
    New-Item -Path "$fake\DefaultIcon" -Force | Out-Null
    Set-ItemProperty -Path "$fake\DefaultIcon" -Name '(default)' -Value 'C:\Windows\System32\shell32.dll,3'
    # A program that owns an extension also has an open command (without it Windows asks the "Open with" ProgIDs, ours
    # included, for the icon: observed 2026-12-12, docs/WINDOWS_INTEGRATION.md 6.7).
    New-Item -Path "$fake\shell\open\command" -Force | Out-Null
    Set-ItemProperty -Path "$fake\shell\open\command" -Name '(default)' -Value 'C:\Windows\System32\notepad.exe "%1"'
    if (-not (Test-Path $pcx)) { New-Item -Path $pcx | Out-Null }  # -Force would recreate the key and drop our values
    Set-ItemProperty -Path $pcx -Name '(default)' -Value 'WICKitSandboxTest.pcx'
    & $cli install --icons --json 2>$null | Out-Null
    $kept = (Get-ItemProperty "$fake\DefaultIcon").'(default)'
    Check 'replace-icons: default keeps the program icon' ($kept -eq 'C:\Windows\System32\shell32.dll,3') "$kept"
    $rep = & $cli install --icons --replace-icons=.pcx --json 2>$null | Out-String
    Set-Content (Join-Path $results 'icons-replace.json') $rep
    $now = (Get-ItemProperty "$fake\DefaultIcon").'(default)'
    Check 'replace-icons: the program icon is replaced by ours' ($now -like "$pf\icons\pcx.ico") "$now"
    Check 'replace-icons: the association is untouched' ((Get-ItemProperty $pcx).'(default)' -eq 'WICKitSandboxTest.pcx') ''
    $s = Get-Status
    Check 'replace-icons: status lists .pcx' ($s -and ($s.icons.replaced -contains '.pcx')) "$($s.icons.replaced)"
    & $cli uninstall --icons --json 2>$null | Out-Null
    $back = (Get-ItemProperty "$fake\DefaultIcon").'(default)'
    Check 'replace-icons: uninstall --icons restores the program icon exactly' ($back -eq 'C:\Windows\System32\shell32.dll,3') "$back"
    # 3e. --icons-exclude: .tga left out of the pack gets no icon; the choice is kept by status and by a plain
    # `install --icons`; `none` gives it back.
    $ex = & $cli install --icons --icons-exclude=.tga --json 2>$null | Out-String
    Set-Content (Join-Path $results 'icons-exclude.json') $ex
    Check 'icons-exclude: .tga has no ProgID of ours' (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\WICKit.tga')) ''
    Check 'icons-exclude: .icb still has its icon' (Test-Path 'Registry::HKEY_CLASSES_ROOT\WICKit.icb') ''
    $s = Get-Status
    Check 'icons-exclude: status lists .tga as excluded' ($s -and ($s.icons.excluded -contains '.tga')) "$($s.icons.excluded)"
    & $cli install --icons --json 2>$null | Out-Null
    Check 'icons-exclude: kept by a later install --icons' (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\WICKit.tga')) ''
    & $cli install --icons --icons-exclude=none --json 2>$null | Out-Null
    Check 'icons-exclude: none gives the icon back' (Test-Path 'Registry::HKEY_CLASSES_ROOT\WICKit.tga') ''
    Remove-Item -Path $fake -Recurse -Force -ErrorAction SilentlyContinue
    if ($null -eq $pcxBefore) { Remove-Item -Path $pcx -Recurse -Force -ErrorAction SilentlyContinue } else { Set-ItemProperty -Path $pcx -Name '(default)' -Value $pcxBefore }

    # 4. Running the downloaded exe again in silent Installer mode: idempotent.
    $code = Invoke-App @('--install', '--silent', '--modules', 'legacy')
    Check 'installer again: exit 0' ($code -eq 0) "exit=$code"

    Uninstall-All 'installer'

    # 5. Silent Portable mode.
    $code = Invoke-App @('--install', '--portable', '--silent', '--modules', 'legacy')
    Check 'portable silent: exit 0' ($code -eq 0) "exit=$code"
    Check 'portable: runtime installed' (Test-Path (Join-Path $pf 'tools\wickit.exe'))
    Check 'portable: app not copied' (-not (Test-Path (Join-Path $pf 'WICKit.exe')))
    Check 'portable: no shortcut' (-not (Test-Path $lnk))
    Check 'portable: nothing added to Open with' (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\WICKit.Image'))
    $s = Get-Status
    Check 'portable: status mode' ($s -and $s.runtime.mode -eq 'portable') "$($s.runtime.mode)"
    Uninstall-All 'portable'

    # 6. No extracted package left in %TEMP%.
    Start-Sleep -Seconds 3
    $left = @(Get-ChildItem $env:TEMP -Directory -Filter 'WICKit-package-*' -ErrorAction SilentlyContinue)
    Check 'no extracted package left in %TEMP%' ($left.Count -eq 0) "$($left.Count) folder(s)"
}
catch {
    Check 'guest script' $false $_.Exception.Message
}
finally {
    Copy-Item (Join-Path $env:TEMP 'WICKit-install.log') $results -ErrorAction SilentlyContinue
    $failed = @($checks | Where-Object { -not $_.ok }).Count
    [ordered]@{ ok = ($failed -eq 0); failed = $failed; checks = $checks } | ConvertTo-Json -Depth 4 |
        Set-Content (Join-Path $results 'result.json') -Encoding UTF8
    Set-Content (Join-Path $results 'done') ''
}
