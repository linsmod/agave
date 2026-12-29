# tools/run_progressive_canvas_tests.ps1
#
# Canvas 2D progressive repaint (docs/ref-progressive-repaint.md).
#
# With AGB_PROGRESSIVE_CANVAS=tile16, the first large fillRect of each browser frame
# is masked by the tile16 repaint mask (odd tiles rotated 90 degrees, cell order
# 0 5 9 C F A 6 3 7 B E D 8 4 1 2, step 4 -> 4 frames/cycle at this size).
# tools/pages/progressive_canvas/progressive_canvas_probe.html draws red in full on frame 0
# and then blue on the following #N frames, so one screenshot per N proves:
#
#   N=1: ranks 0..3 (cells 0,5,9,C) turn blue, the rest stays red
#   N=2: ranks 4..7 (cells F,A,6,3) turn blue too
#   N=4: all 16 cells are blue (one complete cycle)
#   off: without the env var the first blue fillRect is immediate (all blue)
#
# progressive_canvas_edges.html adds tile16 edge cases under the same env:
#   ?mode=odd      non-multiple-of-16 canvas (650x430), pattern clamped
#   ?mode=clip     masked fill under a clip rect
#   ?mode=subrect  masked fillRect with a non-zero origin (canvas-anchored)
#   ?mode=overlay  small solid fillRect drawn in the same frame after the mask
#   ?mode=alpha    masked fill with globalAlpha=0.5
#
# Usage:
#   pwsh -File tools/run_progressive_canvas_tests.ps1
#   pwsh -File tools/run_progressive_canvas_tests.ps1 -BuildDir build-zig-native

param(
    [string]$BuildDir = 'build-zig-native'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root $BuildDir
$exe = Join-Path $build 'agave_shell.exe'
$page = Join-Path $root 'tools/pages/progressive_canvas/progressive_canvas_probe.html'
$pixelCheck = Join-Path $root 'tools/pixel_check.py'

if (-not (Test-Path $exe)) { throw "agave_shell.exe not found: $exe" }
if (-not (Test-Path $page)) { throw "page not found: $page" }

Import-Module (Join-Path $PSScriptRoot 'TestParallel.psm1') -Force -DisableNameChecking
$run = New-TestRun -Suite 'progressive_canvas'
$shotDir = Join-Path $run.Dir 'shots'
New-Item -ItemType Directory -Force -Path $shotDir | Out-Null

$failures = 0
$baseUrl = "file:///$($page -replace '\\','/')"
$timeout = 30000

function StartShot {
    param([string]$Name, [int]$Frames, [hashtable]$Env, [string]$Query = '')

    $url = "$baseUrl$Query#$Frames"
    $shot = Join-Path $shotDir "$Name.png"
    $job = Start-TestProbe -Run $run -Name $Name -Url $url -Wait 1200 -Settle 120 -Timeout $timeout `
        -Env $Env `
        -RawArgs @('--probe', $url, '--wait', '1200', '--settle', '120', '--timeout', "$timeout", '--shot', $shot)
    return [pscustomobject]@{ Name = $Name; Job = $job; Shot = $shot }
}

function Check {
    param([string]$Name, [bool]$Ok, [string]$Detail)

    if ($Ok) {
        Write-Host ("PASS  {0}" -f $Name)
    } else {
        $script:failures++
        Write-Host ("FAIL  {0}" -f $Name)
        if ($Detail) { Write-Host ("      " + $Detail.Trim()) }
    }
}

function VerifyShot {
    param($Case, [string[]]$Pixels)

    $res = Complete-TestProbe -Job $Case.Job
    if ($res.Code -ne 0 -or -not (Test-Path $Case.Shot)) {
        Check $Case.Name $false ("probe exit {0}: {1}" -f $res.Code, $res.Text)
        return
    }
    $px = (& python $pixelCheck $Case.Shot @Pixels 2>&1) -join "`n"
    Check $Case.Name ($LASTEXITCODE -eq 0) $px
}

$progressiveEnv = @{ AGB_PROGRESSIVE_CANVAS = 'tile16' }
$c1 = StartShot -Name 'tile16_f1' -Frames 1 -Env $progressiveEnv
$c2 = StartShot -Name 'tile16_f2' -Frames 2 -Env $progressiveEnv
$c4 = StartShot -Name 'tile16_f4' -Frames 4 -Env $progressiveEnv
$off = StartShot -Name 'progressive_off' -Frames 1 -Env @{}

$edgesPage = Join-Path $root 'tools/pages/progressive_canvas/progressive_canvas_edges.html'
if (-not (Test-Path $edgesPage)) { throw "page not found: $edgesPage" }
$baseUrl = "file:///$($edgesPage -replace '\\','/')"
$edgeOdd = StartShot -Name 'edge_odd' -Frames 1 -Env $progressiveEnv -Query '?mode=odd'
$edgeClip = StartShot -Name 'edge_clip' -Frames 1 -Env $progressiveEnv -Query '?mode=clip'
$edgeSubrect = StartShot -Name 'edge_subrect' -Frames 1 -Env $progressiveEnv -Query '?mode=subrect'
$edgeOverlay = StartShot -Name 'edge_overlay' -Frames 1 -Env $progressiveEnv -Query '?mode=overlay'
$edgeAlpha = StartShot -Name 'edge_alpha' -Frames 1 -Env $progressiveEnv -Query '?mode=alpha'

# Cell positions in the unrotated (even parity) tile at (0,0):
#   0 rank0 (2,2), 5 rank1 (5,5), 9 rank2 (5,9), C rank3 (1,13),
#   F rank4 (13,13), 3 rank7 (13,1).
# Odd tile at (1,0) is rotated 90 degrees: local (1,13) maps to cell 0
# (pixel 17,13), local (2,5) maps to cell 2 rank15 (pixel 18,5).
VerifyShot $c1 @(
    '2,2,0000ff', '5,5,0000ff', '5,9,0000ff', '1,13,0000ff',
    '17,13,0000ff', '100,100,0000ff',
    '13,13,ff0000', '18,5,ff0000', '9,1,ff0000'
)
VerifyShot $c2 @(
    '13,13,0000ff', '13,1,0000ff', '100,100,0000ff',
    '13,5,ff0000'
)
VerifyShot $c4 @(
    '13,13,0000ff', '2,2,0000ff', '100,100,0000ff'
)
VerifyShot $off @(
    '13,13,0000ff', '100,100,0000ff'
)

# Edge cases on 650x430 (not a multiple of 16):
#   odd     - last partial row/column still receives the repaint mask;
#   clip    - outside the clip stays red, inside follows the repaint mask;
#   subrect - fillRect(30,20,600,410) keeps the canvas-anchored tile pattern;
#   overlay - a same-frame solid overlay stays green over repaint-masked blue;
#   alpha   - globalAlpha=0.5 blends blue over red only on repainted pixels (80007f).
VerifyShot $edgeOdd @(
    '640,417,0000ff', '644,420,0000ff', '644,424,0000ff', '100,100,0000ff',
    '649,421,ff0000', '645,429,ff0000', '13,13,ff0000'
)
VerifyShot $edgeClip @(
    '51,50,0000ff', '100,105,0000ff',
    '2,2,ff0000', '17,13,ff0000', '2,33,ff0000', '352,32,ff0000'
)
VerifyShot $edgeSubrect @(
    '48,44,0000ff', '100,100,0000ff', '48,429,0000ff',
    '100,140,ff0000', '2,2,ff0000', '100,10,ff0000', '644,100,ff0000'
)
VerifyShot $edgeOverlay @(
    '2,2,00ff00', '13,13,00ff00', '31,31,00ff00',
    '32,2,0000ff', '100,100,0000ff', '13,33,ff0000'
)
VerifyShot $edgeAlpha @(
    '2,2,80007f', '100,100,80007f', '13,13,ff0000', '9,1,ff0000'
)

Remove-TestRun -Run $run -Failures $failures

if ($failures -gt 0) {
    Write-Host ("{0} progressive canvas check(s) failed" -f $failures)
    exit 1
}
Write-Host 'all progressive canvas checks passed'
exit 0