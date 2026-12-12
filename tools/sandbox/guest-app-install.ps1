<#
.SYNOPSIS
    Guest side of test-app-install.ps1: silent install of the single OmniCodec.exe in Installer then Portable
    mode, checks, start of the installed app, uninstall --all. Runs in the signed-in sandbox session.
    Writes C:\OmniCodec\results\log.txt, result.json, then the file "done".
#>
$ErrorActionPreference = 'Continue'
$results = 'C:\OmniCodec\results'
$log = Join-Path $results 'log.txt'
$checks = [System.Collections.Generic.List[object]]::new()
function Say([string]$m) { Add-Content -Path $log -Value "$(Get-Date -Format HH:mm:ss) $m" }
# Diagnostic: what AssocQueryStringW(ASSOCSTR_DEFAULTICON) answers, with ASSOCF_NONE and ASSOCF_INIT_IGNOREUNKNOWN.
Add-Type -Namespace Diag -Name Assoc -MemberDefinition @'
[DllImport("shlwapi.dll", CharSet = CharSet.Unicode)]
public static extern int AssocQueryStringW(int flags, int str, string assoc, string extra, System.Text.StringBuilder outBuf, ref int size);
'@
function Write-IconDiag([string]$when) {
    foreach ($e in '.tga', '.icb', '.xpm') {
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

function Check([string]$name, [bool]$ok, [string]$detail = '') {
    $checks.Add([ordered]@{ name = $name; ok = $ok; detail = $detail })
    Say "$(if ($ok) { 'OK    ' } else { 'FAILED' }) $name $detail"
}

$pf = Join-Path $env:ProgramFiles 'OmniCodec'
$lnk = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\OmniCodec.lnk'
$apps = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OmniCodec'
$downloads = Join-Path $env:USERPROFILE 'Downloads'
New-Item -ItemType Directory -Force $downloads | Out-Null
$exe = Join-Path $downloads 'OmniCodec.exe'
Copy-Item 'C:\OmniCodec\app\OmniCodec.exe' $exe -Force

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
Say "user $($id.Name), elevated: $(([Security.Principal.WindowsPrincipal]$id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator))"

function Invoke-App([string[]]$arguments, [int]$timeout = 240) {
    $p = Start-Process $exe -ArgumentList $arguments -PassThru
    if (-not $p.WaitForExit($timeout * 1000)) { $p.Kill(); return 'timeout' }
    return $p.ExitCode
}
function Get-Status {
    $cli = Join-Path $pf 'tools\omnicodec.exe'
    if (-not (Test-Path $cli)) { return $null }
    try { & $cli status --json 2>$null | Out-String | ConvertFrom-Json } catch { $null }
}
function Uninstall-All([string]$label) {
    $cli = Join-Path $pf 'tools\omnicodec.exe'
    $out = & $cli uninstall --all --json 2>&1 | Out-String
    Set-Content (Join-Path $results "uninstall-$label.json") $out
    $deadline = (Get-Date).AddSeconds(30)
    while ((Test-Path $pf) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
    Check "$label uninstall: runtime folder gone" (-not (Test-Path $pf))
    Check "$label uninstall: Apps entry gone" (-not (Test-Path $apps))
    Check "$label uninstall: no shortcut" (-not (Test-Path $lnk))
    Check "$label uninstall: no OmniCodec ProgID left" (-not (Test-Path 'Registry::HKEY_CLASSES_ROOT\OmniCodec.tga'))
}

try {
    Write-IconDiag 'fresh'
    # 1. Bad arguments: exit code 2, nothing installed.
    $code = Invoke-App @('--install', '--silent', '--frob') 60
    Check 'bad arguments: exit 2' ($code -eq 2) "exit=$code"
    Check 'bad arguments: nothing installed' (-not (Test-Path $pf))

    # 2. Silent Installer mode.
    $code = Invoke-App @('--install', '--silent', '--modules', 'legacy')
    Check 'installer silent: exit 0' ($code -eq 0) "exit=$code"
    Check 'installer: app copied' (Test-Path (Join-Path $pf 'OmniCodec.exe'))
    Check 'installer: CLI copied' (Test-Path (Join-Path $pf 'tools\omnicodec.exe'))
    Check 'installer: legacy module copied' (Test-Path (Join-Path $pf 'modules\img_legacy.dll'))
    Check 'installer: Start menu shortcut' (Test-Path $lnk)
    if (Test-Path $lnk) {
        $target = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk).TargetPath
        Check 'installer: shortcut target' ($target -eq (Join-Path $pf 'OmniCodec.exe')) $target
    }
    $icon = (Get-ItemProperty $apps -ErrorAction SilentlyContinue).DisplayIcon
    Check 'installer: Apps DisplayIcon is the app' ($icon -eq "$(Join-Path $pf 'OmniCodec.exe'),0") "$icon"
    $s = Get-Status
    Check 'installer: status mode' ($s -and $s.runtime.mode -eq 'installer') "$($s.runtime.mode)"
    $legacy = $s.modules | Where-Object id -eq 'legacy'
    Check 'installer: legacy registered' ($legacy -and $legacy.installed) ''
    Check 'installer: .tga registered' ((Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\.tga' -ErrorAction SilentlyContinue) -ne $null)

    # 3. The installed app starts (window shown) and finds its runtime.
    if (-not (Test-Path (Join-Path $pf 'OmniCodec.exe'))) { throw 'installed app missing: later checks skipped' }
    $app = Start-Process (Join-Path $pf 'OmniCodec.exe') -PassThru
    $deadline = (Get-Date).AddSeconds(45)
    do { Start-Sleep -Milliseconds 500; $app.Refresh() } until ($app.MainWindowHandle -ne 0 -or $app.HasExited -or (Get-Date) -gt $deadline)
    Check 'installed app: window shown' ($app.MainWindowHandle -ne 0) "title=$($app.MainWindowTitle)"
    if (-not $app.HasExited) { $app.CloseMainWindow() | Out-Null; if (-not $app.WaitForExit(10000)) { $app.Kill() } }

    Write-IconDiag 'after-install'
    # 3b. Icon pack (WINDOWS_INTEGRATION 6.4): .tga has no icon on a fresh Windows, so ours is registered.
    $cli = Join-Path $pf 'tools\omnicodec.exe'
    $icons = & $cli install --icons --json 2>$null | Out-String
    Set-Content (Join-Path $results 'icons-install.json') $icons
    $iconsDoc = $null; try { $iconsDoc = $icons | ConvertFrom-Json } catch { }
    Check 'icons: install --icons ok' ($iconsDoc -and $iconsDoc.ok) "$($iconsDoc.message)"
    $progId = (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\.tga' -ErrorAction SilentlyContinue).'(default)'
    Check 'icons: .tga uses the OmniCodec ProgID' ($progId -eq 'OmniCodec.tga') "$progId"
    $iconValue = (Get-ItemProperty 'Registry::HKEY_CLASSES_ROOT\OmniCodec.tga\DefaultIcon' -ErrorAction SilentlyContinue).'(default)'
    $iconFile = if ($iconValue) { ($iconValue -split ',')[0].Trim('"') } else { '' }
    Check 'icons: DefaultIcon points to a shipped .ico' ($iconFile -and (Test-Path $iconFile) -and $iconFile.StartsWith($pf)) "$iconValue"
    $s = Get-Status
    Check 'icons: status icons.enabled' ($s -and $s.icons.enabled) ''

    # 4. Running the downloaded exe again in silent Installer mode: idempotent.
    $code = Invoke-App @('--install', '--silent', '--modules', 'legacy')
    Check 'installer again: exit 0' ($code -eq 0) "exit=$code"

    Uninstall-All 'installer'

    # 5. Silent Portable mode.
    $code = Invoke-App @('--install', '--portable', '--silent', '--modules', 'legacy')
    Check 'portable silent: exit 0' ($code -eq 0) "exit=$code"
    Check 'portable: runtime installed' (Test-Path (Join-Path $pf 'tools\omnicodec.exe'))
    Check 'portable: app not copied' (-not (Test-Path (Join-Path $pf 'OmniCodec.exe')))
    Check 'portable: no shortcut' (-not (Test-Path $lnk))
    $s = Get-Status
    Check 'portable: status mode' ($s -and $s.runtime.mode -eq 'portable') "$($s.runtime.mode)"
    Uninstall-All 'portable'

    # 6. No extracted package left in %TEMP%.
    Start-Sleep -Seconds 3
    $left = @(Get-ChildItem $env:TEMP -Directory -Filter 'OmniCodec-package-*' -ErrorAction SilentlyContinue)
    Check 'no extracted package left in %TEMP%' ($left.Count -eq 0) "$($left.Count) folder(s)"
}
catch {
    Check 'guest script' $false $_.Exception.Message
}
finally {
    Copy-Item (Join-Path $env:TEMP 'OmniCodec-install.log') $results -ErrorAction SilentlyContinue
    $failed = @($checks | Where-Object { -not $_.ok }).Count
    [ordered]@{ ok = ($failed -eq 0); failed = $failed; checks = $checks } | ConvertTo-Json -Depth 4 |
        Set-Content (Join-Path $results 'result.json') -Encoding UTF8
    Set-Content (Join-Path $results 'done') ''
}
