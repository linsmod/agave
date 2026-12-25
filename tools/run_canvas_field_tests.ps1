# tools/run_canvas_field_tests.ps1
#
# Canvas 2D field-driven progressive fill (docs/ref-canvas-field.md).
#
# With AGB_CANVAS_FIELD=tile16, the first large fillRect of each browser frame
# is masked by the 16x16 tile field (odd tiles rotated 90 degrees, cell order
# 0 5 9 C F A 6 3 7 B E D 8 4 1 2, step 4 -> 4 frames/cycle at this size).
# tools/pages/canvas_field/canvas_field_probe.html draws red in full on frame 0
# and then blue on the following #N frames, so one screenshot per N proves:
#
#   N=1: ranks 0..3 (cells 0,5,9,C) turn blue, the rest stays red
#   N=2: ranks 4..7 (cells F,A,6,3) turn blue too
#   N=4: all 16 cells are blue (one complete cycle)
#   off: without the env var the first blue fillRect is immediate (all blue)
#
# Usage:
#   pwsh -File tools/run_canvas_field_tests.ps1
#   pwsh -File tools/run_canvas_field_tests.ps1 -BuildDir build-zig-native

param(
    [string]$BuildDir = 'build-zig-native'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root $BuildDir
$exe = Join-Path $build 'agave_shell.exe'
$page = Join-Path $root 'tools/pages/canvas_field/canvas_field_probe.html'
$pixelCheck = Join-Path $root 'tools/pixel_check.py'

if (-not (Test-Path $exe)) { throw "agave_shell.exe not found: $exe" }
if (-not (Test-Path $page)) { throw "page not found: $page" }

Import-Module (Join-Path $PSScriptRoot 'TestParallel.psm1') -Force -DisableNameChecking
$run = New-TestRun -Suite 'canvas_field'
$shotDir = Join-Path $run.Dir 'shots'
New-Item -ItemType Directory -Force -Path $shotDir | Out-Null

$failures = 0
$baseUrl = "file:///$($page -replace '\\','/')"
$timeout = 30000

function StartShot {
    param([string]$Name, [int]$Frames, [hashtable]$Env)

    $url = "$baseUrl#$Frames"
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

$fieldEnv = @{ AGB_CANVAS_FIELD = 'tile16' }
$c1 = StartShot -Name 'tile16_f1' -Frames 1 -Env $fieldEnv
$c2 = StartShot -Name 'tile16_f2' -Frames 2 -Env $fieldEnv
$c4 = StartShot -Name 'tile16_f4' -Frames 4 -Env $fieldEnv
$off = StartShot -Name 'field_off' -Frames 1 -Env @{}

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

Remove-TestRun -Run $run -Failures $failures

if ($failures -gt 0) {
    Write-Host ("{0} canvas field check(s) failed" -f $failures)
    exit 1
}
Write-Host 'all canvas field checks passed'
exit 0