<#
.SYNOPSIS
    Launches OmniCodec.exe against the fake CLI, walks every page through UI Automation (by the
    accessible names) and saves small PNG screenshots, in the light and dark themes.

.DESCRIPTION
    Development aid for docs/notes/ui-screenshots (Windows PowerShell 5.1: UIAutomationClient).
    The fake omnicodec.exe must sit in <app>\tools (ui\build.ps1 -Screenshots does it). Nothing is elevated:
    the Apply dialog is opened and cancelled.
#>
param(
    [Parameter(Mandatory)] [string]$AppExe,
    [Parameter(Mandatory)] [string]$OutDir,
    [string[]]$Themes = @('light', 'dark'),
    [int]$Width = 1100,
    [int]$Height = 760
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Win {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int s);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
}
'@
New-Item -ItemType Directory -Force $OutDir | Out-Null
$AE = [System.Windows.Automation.AutomationElement]
$TS = [System.Windows.Automation.TreeScope]

function Find-ByName($root, [string]$name) {
    $cond = New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, $name)
    for ($i = 0; $i -lt 40; $i++) {
        $e = $root.FindFirst($TS::Descendants, $cond)
        if ($e) { return $e }
        Start-Sleep -Milliseconds 250
    }
    if ($script:hwnd) { Save-Shot $script:hwnd (Join-Path $OutDir 'failure.png') }
    throw "UI element not found: $name"
}

function Select-Item($e) {
    $p = $null
    if ($e.TryGetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select(); return }
    if ($e.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$p)) { $p.Invoke(); return }
    throw 'element cannot be selected'
}

function Save-Shot($hwnd, [string]$file) {
    [Win]::SetForegroundWindow($hwnd) | Out-Null
    Start-Sleep -Milliseconds 700
    $r = New-Object Win+RECT
    [Win]::DwmGetWindowAttribute($hwnd, 9, [ref]$r, 16) | Out-Null   # DWMWA_EXTENDED_FRAME_BOUNDS
    $w = $r.Right - $r.Left; $h = $r.Bottom - $r.Top
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)
    # Small PNG: at most 1000 px wide.
    $scale = [Math]::Min(1.0, 1000.0 / $w)
    $small = New-Object System.Drawing.Bitmap ([int]($w * $scale)), ([int]($h * $scale))
    $g2 = [System.Drawing.Graphics]::FromImage($small)
    $g2.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g2.DrawImage($bmp, 0, 0, $small.Width, $small.Height)
    $small.Save($file, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $g2.Dispose(); $bmp.Dispose(); $small.Dispose()
    Write-Host "  $file"
}

$fakeState = Join-Path (Split-Path $AppExe) 'tools\fake-state.json'
foreach ($theme in $Themes) {
    $settings = Join-Path $env:TEMP "omnicodec-ui-shots-$theme.json"
    $themeValue = if ($theme -eq 'dark') { 2 } else { 1 }
    Set-Content $settings "{ `"CliPath`": null, `"Theme`": $themeValue }" -Encoding UTF8
    # Same starting point for each theme: web + legacy installed, runtime not installed.
    Set-Content $fakeState '{"Runtime":false,"Modules":{"web":[".jxl",".flif"],"legacy":[".tga",".pcx"]}}' -Encoding ASCII

    $env:OMNICODEC_APP_SETTINGS = $settings
    $proc = Start-Process $AppExe -PassThru
    try {
        for ($i = 0; $i -lt 120 -and $proc.MainWindowHandle -eq 0; $i++) { Start-Sleep -Milliseconds 250; $proc.Refresh() }
        $hwnd = $proc.MainWindowHandle
        $script:hwnd = $hwnd
        if ($hwnd -eq 0) { throw 'no window' }
        $scale = [Win]::GetDpiForWindow($hwnd) / 96.0
        [Win]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, [int]($Width * $scale), [int]($Height * $scale), 0x0040) | Out-Null
        $root = $AE::FromHandle($hwnd)
        Start-Sleep -Seconds 2

        $web = Find-ByName $root 'WebP, JPEG XL, FLIF'
        $p = $null
        if ($web.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$p)) { $p.Expand() }
        $heif = Find-ByName $root 'HEIC, AVIF, BPG'
        if ($heif.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$p)) { $p.Expand() }
        Start-Sleep -Milliseconds 600
        Save-Shot $hwnd (Join-Path $OutDir "formats-$theme.png")

        # Change the selection and open the Apply dialog (then cancel it).
        $toggle = Find-ByName $root 'Activer le module HEIC, AVIF, BPG'
        if ($toggle.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern, [ref]$p)) { $p.Toggle() }
        $apply = Find-ByName $root 'Appliquer…'
        Select-Item $apply
        Start-Sleep -Milliseconds 800
        Save-Shot $hwnd (Join-Path $OutDir "apply-dialog-$theme.png")
        Select-Item (Find-ByName $root 'Annuler')
        Start-Sleep -Milliseconds 500

        foreach ($page in @(@('État', 'status'), @('Aperçu', 'preview'), @('Paramètres', 'settings'))) {
            Select-Item (Find-ByName $root $page[0])
            Start-Sleep -Milliseconds 1500
            Save-Shot $hwnd (Join-Path $OutDir "$($page[1])-$theme.png")
        }
    }
    finally {
        if (-not $proc.HasExited) { $proc.CloseMainWindow() | Out-Null; Start-Sleep -Milliseconds 800 }
        if (-not $proc.HasExited) { $proc.Kill() }
        Remove-Item Env:\OMNICODEC_APP_SETTINGS -ErrorAction SilentlyContinue
    }
}
