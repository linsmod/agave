# tools/check_app_host_window.ps1
#
# Manual host-window check for the app_host custom titlebar drag path
# (commit 814f674). NOT part of the offline suite: it starts the real
# agave_app.exe with a small fixture page and briefly moves the mouse cursor.
#
# What it checks:
#   * the WebView child HWND returns HTTRANSPARENT (-1) for WM_NCHITTEST on a
#     -webkit-app-region: drag rect, so the top-level window can claim it;
#   * the top-level HWND returns HTCAPTION (2) for the same screen point;
#   * a no-drag child region and the page body stay HTCLIENT (1) on both;
#   * a real mouse drag starting in the drag region moves the top-level window.
#
# Usage:
#   pwsh -File tools/check_app_host_window.ps1
#   pwsh -File tools/check_app_host_window.ps1 -BuildDir build-zig-native

param([string]$BuildDir = 'build-zig-native')

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$buildDirPath = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$exe = Join-Path $buildDirPath 'agave_app.exe'
$appDir = Join-Path $root 'tools\pages\app_host_drag'
$runDir = if ([IO.Path]::IsPathRooted($BuildDir)) { Join-Path $buildDirPath 'test-runs\app-host-window' } else { Join-Path $root "$BuildDir\test-runs\app-host-window" }
$exeLog = Join-Path $buildDirPath 'agave_app.log'
$tempLog = Join-Path $env:TEMP 'agave_app.log'

if (-not (Test-Path $exe)) { throw "agave_app.exe not found: $exe" }
if (-not (Test-Path (Join-Path $appDir 'package.json'))) { throw "fixture app not found: $appDir" }

New-Item -ItemType Directory -Force $runDir | Out-Null

$code = @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class W {
  public delegate bool EnumProc(IntPtr h, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int nCmdShow);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern int GetSystemMetrics(int idx);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  public struct RECT { public int left, top, right, bottom; }
  public struct POINT { public int x, y; }

  public static IntPtr FindTop(string cls, uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows(delegate(IntPtr h, IntPtr lp) {
      var sb = new StringBuilder(256);
      GetClassNameW(h, sb, 256);
      if (sb.ToString() != cls) { return true; }
      uint owner;
      GetWindowThreadProcessId(h, out owner);
      if (owner != pid) { return true; }
      found = h;
      return false;
    }, IntPtr.Zero);
    return found;
  }

  public static IntPtr FindChild(IntPtr parent) {
    IntPtr found = IntPtr.Zero;
    EnumChildWindows(parent, delegate(IntPtr h, IntPtr lp) {
      found = h;
      return false;
    }, IntPtr.Zero);
    return found;
  }

  public static IntPtr Hit(IntPtr h, int x, int y) {
    int lp = ((y & 0xffff) << 16) | (x & 0xffff);
    return SendMessage(h, 0x0084, IntPtr.Zero, (IntPtr)lp);
  }

  /* Absolute mouse move normalized to the virtual screen (physical pixels). */
  public static void MoveAbs(int x, int y) {
    int vx = GetSystemMetrics(76), vy = GetSystemMetrics(77);
    int vw = GetSystemMetrics(78), vh = GetSystemMetrics(79);
    int nx = (int)Math.Round((x - vx) * 65535.0 / Math.Max(1, vw - 1));
    int ny = (int)Math.Round((y - vy) * 65535.0 / Math.Max(1, vh - 1));
    mouse_event(0x8000 | 0x0001, (uint)nx, (uint)ny, 0, UIntPtr.Zero);
  }
}
'@
Add-Type -TypeDefinition $code

# Per-Monitor V2 window: keep this script DPI-aware so ClientToScreen and
# GetWindowRect are both in physical pixels.
[void][W]::SetProcessDPIAware()

$savedDebug = $env:AGB_DRAG_DEBUG
$env:AGB_DRAG_DEBUG = '1'
$offsets = @{}
foreach ($f in @($exeLog, $tempLog)) {
    $offsets[$f] = if (Test-Path $f) { (Get-Item $f).Length } else { 0 }
}

function Read-NewLog {
    $parts = @()
    foreach ($f in @($exeLog, $tempLog)) {
        if (-not (Test-Path $f)) { continue }
        $fs = [IO.File]::Open($f, 'Open', 'Read', 'ReadWrite')
        try {
            if ($fs.Length -le $offsets[$f]) { continue }
            [void]$fs.Seek($offsets[$f], 'Begin')
            $sr = New-Object IO.StreamReader($fs)
            $parts += $sr.ReadToEnd()
            $sr.Dispose()
        } finally { $fs.Dispose() }
    }
    return ($parts -join "`n")
}

$failed = 0
$proc = $null
try {
    $proc = Start-Process -FilePath $exe -ArgumentList @($appDir) -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput (Join-Path $runDir 'out.txt') `
        -RedirectStandardError (Join-Path $runDir 'err.txt')

    $top = [IntPtr]::Zero
    for ($i = 0; $i -lt 60 -and $top -eq [IntPtr]::Zero; $i++) {
        Start-Sleep -Milliseconds 100
        $top = [W]::FindTop('AgaveAppWindow', [uint32]$proc.Id)
    }
    if ($top -eq [IntPtr]::Zero) { throw 'AgaveAppWindow not found (of our own pid)' }

    # Wait until the preload drag-region scan has reported rects to the host.
    $rectsReady = $false
    for ($i = 0; $i -lt 60; $i++) {
        $log = Read-NewLog
        if ($log -match '\[drag\] regions drag=1 nodrag=2') { $rectsReady = $true; break }
        Start-Sleep -Milliseconds 100
    }
    $log = Read-NewLog
    $regionLines = ($log -split "`n" | Where-Object { $_ -match '\[drag\] (regions|D\d=|N\d=)' } | ForEach-Object { $_.Trim() })
    foreach ($line in $regionLines) { Write-Host ("      " + $line) }
    if (-not $rectsReady) { throw "drag regions not reported (expected drag=1 nodrag=2)`n$($regionLines -join "`n")" }

    $view = [W]::FindChild($top)
    if ($view -eq [IntPtr]::Zero) { throw 'WebView child HWND not found' }
    $cls = New-Object Text.StringBuilder 128
    [void][W]::GetClassNameW($view, $cls, 128)
    Start-Sleep -Milliseconds 300

    $dpi = [W]::GetDpiForWindow($top)
    $wr = New-Object W+RECT
    [void][W]::GetWindowRect($top, [ref]$wr)
    Write-Host ("      top hwnd=0x{0:X} view=0x{1:X} ({2}) dpi={3} rect={4},{5} {6}x{7}" -f `
        $top.ToInt64(), $view.ToInt64(), $cls.ToString(), $dpi,
        $wr.left, $wr.top, ($wr.right - $wr.left), ($wr.bottom - $wr.top))

    function Screen-PointOfCss([int]$ux, [int]$uy) {
        $pt = New-Object W+POINT
        $pt.x = [int][Math]::Round($ux * $dpi / 96.0)
        $pt.y = [int][Math]::Round($uy * $dpi / 96.0)
        [void][W]::ClientToScreen($view, [ref]$pt)
        return $pt
    }

    function Check-Hit([string]$name, [int]$ux, [int]$uy, [int]$wantChild, [int]$wantTop) {
        $pt = Screen-PointOfCss $ux $uy
        $hc = [int][W]::Hit($view, $pt.x, $pt.y)
        $ht = [int][W]::Hit($top, $pt.x, $pt.y)
        $ok = ($hc -eq $wantChild -and $ht -eq $wantTop)
        $tag = if ($ok) { 'PASS' } else { 'FAIL'; $script:failed++ }
        Write-Host ("[{0}] hit {1} css=({2},{3}) screen=({4},{5}) child={6} top={7} (want {8}/{9})" -f `
            $tag, $name, $ux, $uy, $pt.x, $pt.y, $hc, $ht, $wantChild, $wantTop)
    }

    # Fixture layout (CSS px): #bar = drag 0..width x 0..40, #btn = no-drag 20..80 x 8..32.
    Check-Hit 'drag-bar' 300 20 -1 2
    Check-Hit 'no-drag-button' 50 20 1 1
    Check-Hit 'no-drag-top-right-corner' 495 3 1 1
    Check-Hit 'content-body' 200 160 1 1

    # Maximized: client origin is rcWork while the resize borders are skipped;
    # the drag region must still hit HTCAPTION so a maximized window can be
    # dragged back to restored state.
    [void][W]::ShowWindow($top, 3)  # SW_MAXIMIZE
    Start-Sleep -Milliseconds 500
    Check-Hit 'maximized-drag-bar' 300 20 -1 2
    Check-Hit 'maximized-no-drag-button' 50 20 1 1
    [void][W]::ShowWindow($top, 9)  # SW_RESTORE
    Start-Sleep -Milliseconds 500

    $hitLines = (Read-NewLog) -split "`n" | Where-Object { $_ -match '\[drag\] hit ' }
    if ($hitLines | Where-Object { $_ -match 'in=1/0' }) {
        Write-Host ("[PASS] host hit log shows drag in=1/0")
    } else {
        Write-Host "[FAIL] host hit log missing in=1/0"; $failed++
    }

    # Real drag: press in the drag bar and move the cursor; Windows' move loop
    # should follow because the child returns HTTRANSPARENT and top returns
    # HTCAPTION. Skip gracefully when the session has no interactive desktop.
    $r0 = New-Object W+RECT; [void][W]::GetWindowRect($top, [ref]$r0)
    $screenW = [W]::GetSystemMetrics(0)
    $dx = if (($r0.right + 150) -lt $screenW) { 120 } else { -120 }
    $start = Screen-PointOfCss 300 20
    [void][W]::SetForegroundWindow($top)
    Start-Sleep -Milliseconds 250
    [void][W]::SetCursorPos($start.x, $start.y)
    Start-Sleep -Milliseconds 200
    [W]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)  # LEFTDOWN
    Start-Sleep -Milliseconds 150
    $steps = 10
    for ($i = 1; $i -le $steps; $i++) {
        [W]::MoveAbs([int]($start.x + $dx * $i / $steps), $start.y)
        Start-Sleep -Milliseconds 35
    }
    Start-Sleep -Milliseconds 120
    [W]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)  # LEFTUP
    Start-Sleep -Milliseconds 300

    $r1 = New-Object W+RECT; [void][W]::GetWindowRect($top, [ref]$r1)
    $moved = $r1.left - $r0.left
    $dy = $r1.top - $r0.top
    $ok = (($dx -gt 0 -and $moved -ge 60) -or ($dx -lt 0 -and $moved -le -60)) -and ([Math]::Abs($dy) -le 20)
    if ($ok) {
        Write-Host ("[PASS] drag moved window by {0},{1} (wanted about {2},0)" -f $moved, $dy, $dx)
    } else {
        Write-Host ("[FAIL] drag did not move window: delta={0},{1} (wanted about {2},0)" -f $moved, $dy, $dx)
        $failed++
    }
} finally {
    if ($proc -and -not $proc.HasExited) {
        try { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } catch {}
        Start-Sleep -Milliseconds 200
    }
    if ($null -eq $savedDebug) { Remove-Item Env:AGB_DRAG_DEBUG -ErrorAction SilentlyContinue }
    else { $env:AGB_DRAG_DEBUG = $savedDebug }
}

if ($failed -gt 0) {
    Write-Host "FAILED ($failed checks)" -ForegroundColor Red
    exit 1
}
Write-Host 'app_host window checks passed' -ForegroundColor Green
exit 0