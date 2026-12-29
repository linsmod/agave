# tools/run_progressive_background_tests.ps1
#
# Default tile16 progressive repaint for large CSS page backgrounds
# (docs/ref-progressive-repaint.md, "CSS 背景").
#
# tools/pages/progressive_background/progressive_background_probe.html paints a root/body
# background covering a viewport larger than 320x480 and moves a small dot for
# #N animation frames, forcing repeated repaints while the background stays
# unchanged. With AGB_PROGRESSIVE_LOG=1 the engine logs one line per page paint:
#
#   [progressive] full view=WxH scroll=SX,SY frame=F tile=0  first paint / key change
#   [progressive] mask view=WxH scroll=SX,SY frame=F tile=T  tile16 whole-page mask
#
# Cases:
#   solid    - body solid red: first frame full, later frames mask
#   gradient - body linear-gradient: gradient raster path is masked too
#   image    - body background image (32px red tile on blue): image path works
#   small    - viewport 320x480 (exactly the threshold, not "超过"): no repaint log
#   large    - viewport 321x480: repaint log has full view=321x480
#   off      - AGB_PROGRESSIVE_BACKGROUND=0: no repaint log, pixels unchanged
#   resize   - --resize 700x500: root background is fully repainted at the new
#              size (no masked/stale tiles, no brand-background corners)
#
# Usage:
#   pwsh -File tools/run_progressive_background_tests.ps1
#   pwsh -File tools/run_progressive_background_tests.ps1 -BuildDir build-zig-native

param(
    [string]$BuildDir = 'build-zig-native'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root $BuildDir
$exe = Join-Path $build 'agave_shell.exe'
$page = Join-Path $root 'tools/pages/progressive_background/progressive_background_probe.html'
$pixelCheck = Join-Path $root 'tools/pixel_check.py'

if (-not (Test-Path $exe)) { throw "agave_shell.exe not found: $exe" }
if (-not (Test-Path $page)) { throw "page not found: $page" }

Import-Module (Join-Path $PSScriptRoot 'TestParallel.psm1') -Force -DisableNameChecking
$run = New-TestRun -Suite 'progressive_background'
$shotDir = Join-Path $run.Dir 'shots'
New-Item -ItemType Directory -Force -Path $shotDir | Out-Null

$failures = 0
$baseUrl = "file:///$($page -replace '\\','/')"
$timeout = 30000
$logEnv = @{ AGB_PROGRESSIVE_LOG = '1'; AGB_PROGRESSIVE_BACKGROUND = '1' }

function StartCase {
    param([string]$Name, [string]$Query, [hashtable]$Env, [string[]]$Extra = @())

    $url = "$baseUrl$Query#6"
    $shot = Join-Path $shotDir "$Name.png"
    $raw = @('--probe', $url, '--wait', '1200', '--settle', '250', '--timeout', "$timeout")
    if ($Extra.Count -gt 0) { $raw += $Extra }
    $raw += @('--shot', $shot)
    $job = Start-TestProbe -Run $run -Name $Name -Url $url -Wait 1200 -Settle 250 -Timeout $timeout `
        -Env $Env -RawArgs $raw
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

function VerifyCase {
    param($Case, [string[]]$Pixels, [string[]]$MustMatch = @(), [string[]]$MustNotMatch = @(), [bool]$MustNotLog = $false)

    $res = Complete-TestProbe -Job $Case.Job
    if ($res.Code -ne 0 -or -not (Test-Path $Case.Shot)) {
        Check $Case.Name $false ("probe exit {0}: {1}" -f $res.Code, $res.Text)
        return
    }

    $problems = @()
    if ($MustNotLog) {
        if ($res.Text -match '\[progressive\]') { $problems += 'unexpected [progressive] log' }
    }
    foreach ($pat in $MustMatch) {
        if ($res.Text -notmatch $pat) { $problems += "missing log /$pat/" }
    }
    foreach ($pat in $MustNotMatch) {
        if ($res.Text -match $pat) { $problems += "unexpected log /$pat/" }
    }

    $px = (& python $pixelCheck $Case.Shot @Pixels 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0) { $problems += $px }

    Check $Case.Name ($problems.Count -eq 0) (($problems + @($res.Text)) -join "`n")
}

$cSolid = StartCase -Name 'solid' -Query '?mode=solid' -Env $logEnv
$cGradient = StartCase -Name 'gradient' -Query '?mode=gradient' -Env $logEnv
$cImage = StartCase -Name 'image' -Query '?mode=image' -Env $logEnv
$cSmall = StartCase -Name 'small' -Query '?mode=solid' -Env $logEnv -Extra @('--resize', '320x480')
$cLarge = StartCase -Name 'large' -Query '?mode=solid' -Env $logEnv -Extra @('--resize', '321x480')
$cOff = StartCase -Name 'off' -Query '?mode=gradient' -Env @{ AGB_PROGRESSIVE_LOG = '1'; AGB_PROGRESSIVE_BACKGROUND = '0' }
$cResize = StartCase -Name 'resize' -Query '?mode=solid' -Env $logEnv -Extra @('--resize', '700x500')

# Body background 1100x800 red. First paint full, later repaints masked.
VerifyCase $cSolid @('100,100,ff0000', '500,300,ff0000') @(
    '\[progressive\] full view=1100x800 scroll=0,0',
    '\[progressive\] mask view=1100x800 scroll=0,0 frame=\d+ tile=0'
)
# Gradient at top is near red, near bottom near blue.
VerifyCase $cGradient @('100,10,fe0101', '100,790,0101fe') @(
    '\[progressive\] full view=1100x800 scroll=0,0',
    '\[progressive\] mask view=1100x800 scroll=0,0'
)
# Blue body with a 32x32 red image tile at the top-left; image mask path.
VerifyCase $cImage @('10,10,ff0000', '100,100,0000ff') @(
    '\[progressive\] full view=1100x800 scroll=0,0',
    '\[progressive\] mask view=1100x800 scroll=0,0'
)
# Viewport area == 320x480: not "超过", so no repaint log at that size.
VerifyCase $cSmall @('10,10,ff0000') @() @('\[progressive\].*view=320x480')
# Viewport area 321x480: one pixel above, full frame after resize.
VerifyCase $cLarge @('10,10,ff0000') @(
    '\[progressive\] full view=321x480 scroll=0,0'
)
# Disabled: gradients still paint, no repaint log.
VerifyCase $cOff @('100,10,fe0101', '100,790,0101fe') @() @() $true
# Resize: new root background is fully painted at the new size (no stale tiles).
VerifyCase $cResize @('100,490,ff0000', '690,10,ff0000') @(
    '\[progressive\] full view=700x500 scroll=0,0'
)

Remove-TestRun -Run $run -Failures $failures

if ($failures -gt 0) {
    Write-Host ("{0} progressive background check(s) failed" -f $failures)
    exit 1
}
Write-Host 'all progressive background checks passed'
exit 0