# tools/run_perf_regression_tests.ps1
#
# Pixel/dirty invariants for the performance pipeline work (docs/plan-performance.md).
# These are deterministic: they assert *what was repainted* and that the
# fast paths produce exactly the same final pixels as the full-repaint path,
# never wall-clock timings.
#
#   scroll_steps   AGB_SCROLL_BLIT=1 and =0 must give identical pixels after
#                  40 progressive scroll steps, and the dirty log must show a
#                  scroll-classified, narrow-band repaint (not the full viewport).
#   gradient_band  AGB_GRADIENT_BAND=1 and =0 must give identical pixels after a
#                  partial (scrolled) repaint of a long linear-gradient page.
#   glyph_cache    AGB_GLYPH_CACHE=1 and =0 must render the same text within
#                  antialias rounding (per-channel delta <= 32 on < 2% of pixels)
#                  after a full-page text repaint.
#   glyph_clip     AGB_GLYPH_CLIP=1 and =0 must render identical pixels for a
#                  narrow dirty strip over dense text; the dirty log must show
#                  the small strip clip and glyph rejection skips the rest.
#   repaint_coalesce  AGB_REPAINT_COALESCE=1 and =0 must render identical pixels
#                  after an inherited body-color change, and coalescing must fold
#                  the descendant repaints into the single full-view dirty rect.
#   shadow_cache   AGB_SHADOW_CACHE=1 and =0 must render identical pixels for a
#                  card whose background/child repaints every frame, reusing the
#                  cached blurred box-shadow layer instead of blurring per frame.
#   clip_spans     AGB_CLIP_SPANS=1 and =0 must render identical pixels for a
#                  rounded-rect card clip (span-batched path clipping vs legacy
#                  per-pixel hit testing).
#   blend_fast     AGB_BLEND_FAST=1 and =0 must render identical pixels for the
#                  cached shadow layer (inline src-over blend vs generic table
#                  dispatch).
#   shadow_reuse   AGB_SHADOW_REUSE=1 and =0 must render identical pixels for a
#                  box-shadow card moving each frame (translation-independent
#                  cached layer clipped at blend time vs old per-clip cache).
#   transform_rect AGB_TRANSFORM_RECT=1 and =0 must render identical pixels for
#                  an animated transform, while =1 keeps the damage area bounded
#                  to old+new transformed boxes instead of growing from origin.
#   shadow_occlude AGB_SHADOW_OCCLUDE=1 and =0 must render identical pixels for
#                  a card whose opaque background covers the box-shadow interior
#                  (skip blending the shadow under the opaque background).
#
# Usage:
#   pwsh -File tools/run_perf_regression_tests.ps1 -BuildDir build-perf

param(
    [string]$BuildDir = 'build-zig-native'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root "$BuildDir\agave_shell.exe"
if (-not (Test-Path $exe)) { throw "agave_shell.exe not found: $exe" }

$scrollUrl = 'file:///' + ((Join-Path $root 'tools/pages/perf/perf_scroll.html') -replace '\\', '/')
$gradUrl = 'file:///' + ((Join-Path $root 'tools/pages/perf/perf_gradient_overlay.html') -replace '\\', '/')
$textUrl = 'file:///' + ((Join-Path $root 'tools/pages/perf/perf_text_move.html') -replace '\\', '/') + '#full'
$textClipUrl = 'file:///' + ((Join-Path $root 'tools/pages/perf/perf_text_clip.html') -replace '\\', '/') + '?steps=40'
$inheritUrl = 'file:///' + ((Join-Path $root 'tools/pages/perf/perf_inherit_color.html') -replace '\\', '/')
$shadowUrl = 'file:///' + ((Join-Path $root 'tools/pages/perf/perf_shadow_card.html') -replace '\\', '/') + '?steps=40'
$moveUrl = 'file:///' + ((Join-Path $root 'tools/pages/perf/perf_shadow_move.html') -replace '\\', '/') + '?steps=40'
$runDir = Join-Path $root "$BuildDir\perf-runs"
New-Item -ItemType Directory -Force -Path $runDir | Out-Null

$failures = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) {
    if ($Ok) { Write-Host "PASS  $Name" }
    else { $script:failures++; Write-Host "FAIL  $Name"; if ($Detail) { Write-Host "      $Detail" } }
}

function RunProbe {
    param([string]$Name, [string]$Url, [hashtable]$Env, [string]$Shot = '')
    $dir = Join-Path $runDir $Name
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $log = Join-Path $dir 'probe.log'
    $cliArgs = @('--probe', $Url, '--resize', '1000x700', '--wait', '1500', '--settle', '200',
              '--timeout', '12000')
    if ($Shot) { $cliArgs += @('--shot', $Shot) }
    $old = @{}
    foreach ($k in $Env.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $Env[$k]) }
    $oldU = [Environment]::GetEnvironmentVariable('AGB_USERDATA')
    [Environment]::SetEnvironmentVariable('AGB_USERDATA', $dir)
    Push-Location $dir
    try {
        & $exe @cliArgs *> $log
        $code = $LASTEXITCODE
    } finally {
        Pop-Location
        [Environment]::SetEnvironmentVariable('AGB_USERDATA', $oldU)
        foreach ($k in $old.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) }
    }
    $text = if (Test-Path $log) { Get-Content $log -Raw } else { '' }
    $shotPath = if ($Shot) { Join-Path $dir $Shot } else { '' }
    return [pscustomobject]@{
        Code = $code
        Log = $text
        Shot = $shotPath
    }
}

# --- scroll_steps -------------------------------------------------------------
$s1 = RunProbe -Name 'scroll_steps_blit' -Url "${scrollUrl}?steps=40" -Env @{ AGB_SCROLL_BLIT = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
$s0 = RunProbe -Name 'scroll_steps_full' -Url "${scrollUrl}?steps=40" -Env @{ AGB_SCROLL_BLIT = '0'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
Check 'scroll_steps: probes exit 0 with screenshots' ($s1.Code -eq 0 -and $s0.Code -eq 0 -and (Test-Path $s1.Shot) -and (Test-Path $s0.Shot)) "codes $($s1.Code)/$($s0.Code)"
if ((Test-Path $s1.Shot) -and (Test-Path $s0.Shot)) {
    $h1 = (Get-FileHash $s1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $s0.Shot -Algorithm SHA256).Hash
    Check 'scroll_steps: blit pixels == full-repaint pixels' ($h1 -eq $h0) "hashes differ"
}
$scrollLines = @([regex]::Matches($s1.Log, '\[dirty\][^\r\n]*') | ForEach-Object { $_.Value })
$scrollFast = @($scrollLines | Where-Object {
    $_ -match 'kinds=[^\s]*\+scroll' -and $_ -match 'clips=2' -and
    ($_ -match 'clipsum=(\d+)' -and [int]$Matches[1] -lt 40000)
})
Check 'scroll_steps: exposed strip uses narrow scroll clip' ($scrollFast.Count -gt 0) "dirty lines: $($scrollLines.Count), last: $($scrollLines | Select-Object -Last 1)"

# --- gradient_band ------------------------------------------------------------
$g1 = RunProbe -Name 'gradient_band_on' -Url "${gradUrl}?scroll=777" -Env @{ AGB_GRADIENT_BAND = '1' } -Shot 'shot.bmp'
$g0 = RunProbe -Name 'gradient_band_off' -Url "${gradUrl}?scroll=777" -Env @{ AGB_GRADIENT_BAND = '0' } -Shot 'shot.bmp'
Check 'gradient_band: probes exit 0 with screenshots' ($g1.Code -eq 0 -and $g0.Code -eq 0 -and (Test-Path $g1.Shot) -and (Test-Path $g0.Shot)) "codes $($g1.Code)/$($g0.Code)"
if ((Test-Path $g1.Shot) -and (Test-Path $g0.Shot)) {
    $h1 = (Get-FileHash $g1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $g0.Shot -Algorithm SHA256).Hash
    Check 'gradient_band: banded pixels == full-shape pixels' ($h1 -eq $h0) "hashes differ"
}

# --- glyph_cache --------------------------------------------------------------
# The cached AA scanline replay rasterizes at the glyph origin and translates by
# an integer offset, so coverage can differ from the outline path by +-1 (and a
# little more where glyphs overlap). Assert both stay visually identical.
$g1 = RunProbe -Name 'glyph_cache_on' -Url $textUrl -Env @{ AGB_GLYPH_CACHE = '1' } -Shot 'shot.bmp'
$g0 = RunProbe -Name 'glyph_cache_off' -Url $textUrl -Env @{ AGB_GLYPH_CACHE = '0' } -Shot 'shot.bmp'
Check 'glyph_cache: probes exit 0 with screenshots' ($g1.Code -eq 0 -and $g0.Code -eq 0 -and (Test-Path $g1.Shot) -and (Test-Path $g0.Shot)) "codes $($g1.Code)/$($g0.Code)"
if ((Test-Path $g1.Shot) -and (Test-Path $g0.Shot)) {
    $b1 = [System.IO.File]::ReadAllBytes($g1.Shot)
    $b0 = [System.IO.File]::ReadAllBytes($g0.Shot)
    if ($b1.Length -ne $b0.Length -or $b1.Length -le 54) {
        Check 'glyph_cache: pixels match outline path within AA rounding' $false "size $($b1.Length) vs $($b0.Length)"
    } else {
        $maxDelta = 0
        $diffPx = 0
        $totalPx = [int](($b1.Length - 54) / 4)
        for ($i = 54; $i -lt $b1.Length; $i += 4) {
            $d = [Math]::Max([Math]::Abs([int]$b1[$i] - [int]$b0[$i]), [Math]::Max([Math]::Abs([int]$b1[$i + 1] - [int]$b0[$i + 1]), [Math]::Abs([int]$b1[$i + 2] - [int]$b0[$i + 2])))
            if ($d -gt 0) { $diffPx++; if ($d -gt $maxDelta) { $maxDelta = $d } }
        }
        $frac = $diffPx / $totalPx
        Check 'glyph_cache: pixels match outline path within AA rounding' ($maxDelta -le 32 -and $frac -lt 0.02) "maxDelta $maxDelta diffPx $diffPx/$totalPx"
    }
}

# --- glyph_clip ---------------------------------------------------------------
# A narrow vertical damage strip over dense text: only glyphs intersecting the
# clip need to be drawn; rejecting wholly clipped glyphs must be byte-identical
# and the dirty log must show the small strip clip.
$gc1 = RunProbe -Name 'glyph_clip_on' -Url $textClipUrl -Env @{ AGB_GLYPH_CLIP = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
$gc0 = RunProbe -Name 'glyph_clip_off' -Url $textClipUrl -Env @{ AGB_GLYPH_CLIP = '0'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
Check 'glyph_clip: probes exit 0 with screenshots' ($gc1.Code -eq 0 -and $gc0.Code -eq 0 -and (Test-Path $gc1.Shot) -and (Test-Path $gc0.Shot)) "codes $($gc1.Code)/$($gc0.Code)"
if ((Test-Path $gc1.Shot) -and (Test-Path $gc0.Shot)) {
    $h1 = (Get-FileHash $gc1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $gc0.Shot -Algorithm SHA256).Hash
    Check 'glyph_clip: rejected-glyph pixels == full-draw pixels' ($h1 -eq $h0) "hashes differ"
}
$gcLines = @([regex]::Matches($gc1.Log, '\[dirty\][^\r\n]*') | ForEach-Object { $_.Value })
$gcStrip = @($gcLines | Where-Object { $_ -match 'clipsum=5600' })
Check 'glyph_clip: narrow text strip repaint frames observed' ($gcStrip.Count -ge 5) "strip repaint frames: $($gcStrip.Count)"
# --- repaint_coalesce ---------------------------------------------------------
# Inherited body color change: body invalidates the full view; coalescing must
# skip the ~240 descendant repaint() calls (few dirty rects, same final pixels).
$c1 = RunProbe -Name 'repaint_coalesce_on' -Url $inheritUrl -Env @{ AGB_REPAINT_COALESCE = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
$c0 = RunProbe -Name 'repaint_coalesce_off' -Url $inheritUrl -Env @{ AGB_REPAINT_COALESCE = '0'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
Check 'repaint_coalesce: probes exit 0 with screenshots' ($c1.Code -eq 0 -and $c0.Code -eq 0 -and (Test-Path $c1.Shot) -and (Test-Path $c0.Shot)) "codes $($c1.Code)/$($c0.Code)"
if ((Test-Path $c1.Shot) -and (Test-Path $c0.Shot)) {
    $h1 = (Get-FileHash $c1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $c0.Shot -Algorithm SHA256).Hash
    Check 'repaint_coalesce: coalesced pixels == uncoalesced pixels' ($h1 -eq $h0) "hashes differ"
}
function DirtyCounts([string]$Log) {
    @([regex]::Matches($Log, '\[dirty\][^\r\n]*\bn=(\d+)') | ForEach-Object { [int]$_.Groups[1].Value })
}
$c1Counts = DirtyCounts $c1.Log
$c0Counts = DirtyCounts $c0.Log
$c1Min = if ($c1Counts.Count -gt 0) { ($c1Counts | Measure-Object -Minimum).Minimum } else { 999 }
$c0Max = if ($c0Counts.Count -gt 0) { ($c0Counts | Measure-Object -Maximum).Maximum } else { 0 }
Check 'repaint_coalesce: inherited color change folds into one dirty rect' ($c1Min -le 2 -and $c0Max -gt 10) "coalesced min n=$c1Min, uncoalesced max n=$c0Max"

# --- shadow_cache -------------------------------------------------------------
# Animated card repaint: box-shadow blur result is cached across frames; cached
# and uncached runs must produce byte-identical final pixels.
$sh1 = RunProbe -Name 'shadow_cache_on' -Url $shadowUrl -Env @{ AGB_SHADOW_CACHE = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
$sh0 = RunProbe -Name 'shadow_cache_off' -Url $shadowUrl -Env @{ AGB_SHADOW_CACHE = '0'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
Check 'shadow_cache: probes exit 0 with screenshots' ($sh1.Code -eq 0 -and $sh0.Code -eq 0 -and (Test-Path $sh1.Shot) -and (Test-Path $sh0.Shot)) "codes $($sh1.Code)/$($sh0.Code)"
if ((Test-Path $sh1.Shot) -and (Test-Path $sh0.Shot)) {
    $h1 = (Get-FileHash $sh1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $sh0.Shot -Algorithm SHA256).Hash
    Check 'shadow_cache: cached pixels == uncached pixels' ($h1 -eq $h0) "hashes differ"
}
$shLines = @([regex]::Matches($sh1.Log, '\[dirty\][^\r\n]*') | ForEach-Object { $_.Value })
$shRepaints = @($shLines | Where-Object { $_ -match 'clipsum=186816' })
Check 'shadow_cache: card shadow repaint frames observed' ($shRepaints.Count -ge 5) "card repaint frames: $($shRepaints.Count)"

# --- clip_spans ---------------------------------------------------------------
# Rounded rect background uses a path clip; rendering must be byte-identical
# whether that clip is resolved row-by-row into spans or per-pixel hit-tested.
# Disable the shadow cache so only the path-clip path differs.
$cs1 = RunProbe -Name 'clip_spans_on' -Url $shadowUrl -Env @{ AGB_CLIP_SPANS = '1'; AGB_SHADOW_CACHE = '0' } -Shot 'shot.bmp'
$cs0 = RunProbe -Name 'clip_spans_off' -Url $shadowUrl -Env @{ AGB_CLIP_SPANS = '0'; AGB_SHADOW_CACHE = '0' } -Shot 'shot.bmp'
Check 'clip_spans: probes exit 0 with screenshots' ($cs1.Code -eq 0 -and $cs0.Code -eq 0 -and (Test-Path $cs1.Shot) -and (Test-Path $cs0.Shot)) "codes $($cs1.Code)/$($cs0.Code)"
if ((Test-Path $cs1.Shot) -and (Test-Path $cs0.Shot)) {
    $h1 = (Get-FileHash $cs1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $cs0.Shot -Algorithm SHA256).Hash
    Check 'clip_spans: span-clipped pixels == per-pixel-clipped pixels' ($h1 -eq $h0) "hashes differ"
}

# --- blend_fast ---------------------------------------------------------------
# Cached shadow layers blend through the src-over fast path; byte-identical
# with the generic operation-table loop.
$bf1 = RunProbe -Name 'blend_fast_on' -Url $shadowUrl -Env @{ AGB_BLEND_FAST = '1'; AGB_SHADOW_CACHE = '1' } -Shot 'shot.bmp'
$bf0 = RunProbe -Name 'blend_fast_off' -Url $shadowUrl -Env @{ AGB_BLEND_FAST = '0'; AGB_SHADOW_CACHE = '1' } -Shot 'shot.bmp'
Check 'blend_fast: probes exit 0 with screenshots' ($bf1.Code -eq 0 -and $bf0.Code -eq 0 -and (Test-Path $bf1.Shot) -and (Test-Path $bf0.Shot)) "codes $($bf1.Code)/$($bf0.Code)"
if ((Test-Path $bf1.Shot) -and (Test-Path $bf0.Shot)) {
    $h1 = (Get-FileHash $bf1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $bf0.Shot -Algorithm SHA256).Hash
    Check 'blend_fast: inline pixels == generic-loop pixels' ($h1 -eq $h0) "hashes differ"
}

# --- shadow_reuse -------------------------------------------------------------
# Moving box-shadow card: the blurred layer is cached independently of its
# absolute position/paint clip and clipped again while blending; reuse and
# legacy per-clip cache must produce identical final pixels.
$sr1 = RunProbe -Name 'shadow_reuse_on' -Url $moveUrl -Env @{ AGB_SHADOW_REUSE = '1'; AGB_SHADOW_CACHE = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
$sr0 = RunProbe -Name 'shadow_reuse_off' -Url $moveUrl -Env @{ AGB_SHADOW_REUSE = '0'; AGB_SHADOW_CACHE = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
Check 'shadow_reuse: probes exit 0 with screenshots' ($sr1.Code -eq 0 -and $sr0.Code -eq 0 -and (Test-Path $sr1.Shot) -and (Test-Path $sr0.Shot)) "codes $($sr1.Code)/$($sr0.Code)"
if ((Test-Path $sr1.Shot) -and (Test-Path $sr0.Shot)) {
    $h1 = (Get-FileHash $sr1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $sr0.Shot -Algorithm SHA256).Hash
    Check 'shadow_reuse: reused pixels == legacy pixels' ($h1 -eq $h0) "hashes differ"
}
$srLines = @([regex]::Matches($sr1.Log, '\[dirty\][^\r\n]*') | ForEach-Object { $_.Value })
$srFrames = @($srLines | Where-Object { $_ -match 'kinds=content' -and $_ -match 'clipsum=(\d+)' -and [int]$Matches[1] -gt 30000 -and [int]$Matches[1] -lt 60000 })
Check 'shadow_reuse: moving card repaint frames observed' ($srFrames.Count -ge 5) "moving repaint frames: $($srFrames.Count)"

# --- transform_rect -----------------------------------------------------------
# A translate animation must damage only old+new transformed boxes. The legacy
# union with the untransformed layout box grows each frame from the origin.
$tr1 = $sr1
$tr0 = RunProbe -Name 'transform_rect_off' -Url $moveUrl -Env @{ AGB_TRANSFORM_RECT = '0'; AGB_SHADOW_REUSE = '1'; AGB_SHADOW_CACHE = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
Check 'transform_rect: probes exit 0 with screenshots' ($tr1.Code -eq 0 -and $tr0.Code -eq 0 -and (Test-Path $tr1.Shot) -and (Test-Path $tr0.Shot)) "codes $($tr1.Code)/$($tr0.Code)"
if ((Test-Path $tr1.Shot) -and (Test-Path $tr0.Shot)) {
    $h1 = (Get-FileHash $tr1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $tr0.Shot -Algorithm SHA256).Hash
    Check 'transform_rect: bounded pixels == legacy pixels' ($h1 -eq $h0) "hashes differ"
}
$trAreas = @([regex]::Matches($tr1.Log, '\[dirty\][^\r\n]*') | ForEach-Object { $_.Value } | Where-Object { $_ -match 'kinds=content' } | ForEach-Object {
    if ($_ -match 'clipsum=(\d+)') { [int]$Matches[1] }
} | Where-Object { $_ -gt 10000 -and $_ -lt 100000 })
$tr0Areas = @([regex]::Matches($tr0.Log, '\[dirty\][^\r\n]*') | ForEach-Object { $_.Value } | Where-Object { $_ -match 'kinds=content' } | ForEach-Object {
    if ($_ -match 'clipsum=(\d+)') { [int]$Matches[1] }
} | Where-Object { $_ -gt 10000 -and $_ -lt 100000 })
$trMax = if ($trAreas.Count -gt 0) { ($trAreas | Measure-Object -Maximum).Maximum } else { 999999 }
$tr0Max = if ($tr0Areas.Count -gt 0) { ($tr0Areas | Measure-Object -Maximum).Maximum } else { 0 }
Check 'transform_rect: animated damage stays bounded' ($trAreas.Count -ge 20 -and $trMax -le 33000 -and $tr0Max -gt 50000) "bounded max clipsum=$trMax, legacy max clipsum=$tr0Max"

# --- shadow_occlude -----------------------------------------------------------
# A solid opaque rounded background covers the interior of the element's own
# box-shadow; skipping the shadow blend under it must leave final pixels intact.
$so1 = RunProbe -Name 'shadow_occlude_on' -Url $shadowUrl -Env @{ AGB_SHADOW_OCCLUDE = '1'; AGB_SHADOW_CACHE = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
$so0 = RunProbe -Name 'shadow_occlude_off' -Url $shadowUrl -Env @{ AGB_SHADOW_OCCLUDE = '0'; AGB_SHADOW_CACHE = '1'; AGB_DIRTY_LOG = '1' } -Shot 'shot.bmp'
Check 'shadow_occlude: probes exit 0 with screenshots' ($so1.Code -eq 0 -and $so0.Code -eq 0 -and (Test-Path $so1.Shot) -and (Test-Path $so0.Shot)) "codes $($so1.Code)/$($so0.Code)"
if ((Test-Path $so1.Shot) -and (Test-Path $so0.Shot)) {
    $h1 = (Get-FileHash $so1.Shot -Algorithm SHA256).Hash
    $h0 = (Get-FileHash $so0.Shot -Algorithm SHA256).Hash
    Check 'shadow_occlude: skipped-shadow pixels == full-blend pixels' ($h1 -eq $h0) "hashes differ"
}
$soLines = @([regex]::Matches($so1.Log, '\[dirty\][^\r\n]*') | ForEach-Object { $_.Value })
$soFrames = @($soLines | Where-Object { $_ -match 'clipsum=186816' })
Check 'shadow_occlude: occluded card repaint frames observed' ($soFrames.Count -ge 5) "card repaint frames: $($soFrames.Count)"

if ($failures -gt 0) {
    Write-Host "PERF REGRESSION FAILED ($failures)"
    exit 1
}
Write-Host 'PERF REGRESSION PASS'
exit 0