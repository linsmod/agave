# tools/run_raf_tests.ps1
#
# requestAnimationFrame is a host-driven rendering-frame hook, not a setTimeout
# shim (docs/arch-raf.md). Against tools/pages/cap_raf.html:
#
#   semantics - callback receives a numeric monotonic timestamp with `this`
#               bound to window; cancelAnimationFrame removes a pending call;
#               an exception in one callback does not stop the rest of the
#               frame; a rAF registered inside a callback runs on a later
#               frame; frames are coalesced to roughly the display interval
#               (not one per engine loop iteration).
#   paint     - the first rAF callback changes the box from blue to green
#               rgb(30,180,60); the screenshot taken after settle must show
#               green (the callback's DOM mutation is laid out and painted).
#
# Hidden-view rAF freeze/resume is covered by run_hidden_view_tests.ps1.
# Expected wall time: ~3 s (probes run together).
#
# Usage:
#   pwsh -File tools/run_raf_tests.ps1
#   pwsh -File tools/run_raf_tests.ps1 -BuildDir build-zig-native

param(
    [string]$BuildDir = 'build-zig-native'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root $BuildDir
$exe = Join-Path $build 'agave_shell.exe'
$page = Join-Path $root 'tools/pages/cap_raf.html'
$pixelCheck = Join-Path $root 'tools/pixel_check.py'

if (-not (Test-Path $exe)) { throw "agave_shell.exe not found: $exe" }
if (-not (Test-Path $page)) { throw "page not found: $page" }

Import-Module (Join-Path $PSScriptRoot 'TestParallel.psm1') -Force -DisableNameChecking
$run = New-TestRun -Suite 'raf'

$failures = 0
$url = "file:///$($page -replace '\\','/')"
$envRaf = @{ AGB_FRAME_MS = '16'; AGB_PROGRESSIVE_BACKGROUND = '0' }
$shotDir = Join-Path $run.Dir 'shot'
New-Item -ItemType Directory -Force -Path $shotDir | Out-Null
$shot = Join-Path $shotDir 'raf.png'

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

$semJob = Start-TestProbe -Run $run -Name 'semantics' -Url $url `
    -Eval 'probeExit(JSON.stringify(window.__rafReport));' `
    -Wait 1100 -Settle 150 -Timeout 30000 -Env $envRaf

$paintJob = Start-TestProbe -Run $run -Name 'paint' -Url $url `
    -RawArgs @('--probe', $url, '--wait', '800', '--settle', '250', '--timeout', '30000',
               '--shot', $shot) `
    -Env $envRaf

$sem = Complete-TestProbe -Job $semJob
$paint = Complete-TestProbe -Job $paintJob

$r = $null
if ($sem.Code -eq 0 -and $sem.Payload) {
    try { $r = $sem.Payload | ConvertFrom-Json } catch { $r = $null }
}

if ($null -eq $r) {
    Check 'semantics: probe produced report' $false ("code={0} payload={1} text={2}" -f $sem.Code, $sem.Payload, $sem.Text)
} else {
    $avgMs = 0.0
    if ($r.frames -gt 1 -and $r.lastTs -gt $r.firstTs) {
        $avgMs = ($r.lastTs - $r.firstTs) / ($r.frames - 1)
    }
    Check 'semantics: callbacks run with window this and numeric ts' `
        ($r.frames -ge 15 -and $r.thisOk -and $r.tsNumber) `
        ("frames={0} thisOk={1} tsNumber={2}" -f $r.frames, $r.thisOk, $r.tsNumber)
    Check 'semantics: timestamps are monotonic' ($r.monotonic) ("monotonic={0} first={1} last={2}" -f $r.monotonic, $r.firstTs, $r.lastTs)
    Check 'semantics: cancelAnimationFrame suppresses the callback' ($r.cancelFired -eq 0) ("cancelFired={0}" -f $r.cancelFired)
    Check 'semantics: throwing callback does not stop the frame' `
        ($r.throwBefore -ge 1 -and $r.throwAfter -ge 1 -and $r.throwSameFrame) `
        ("before={0} after={1} sameFrame={2}" -f $r.throwBefore, $r.throwAfter, $r.throwSameFrame)
    Check 'semantics: nested rAF runs on the next frame' `
        ($r.nestedRuns -ge 1 -and $r.nestedNextFrame) `
        ("nestedRuns={0} nextFrame={1}" -f $r.nestedRuns, $r.nestedNextFrame)
    Check 'semantics: frames are coalesced to the display interval' `
        ($avgMs -ge 8.0 -and $avgMs -le 45.0) `
        ("frames={0} avgMs={1:N1}" -f $r.frames, $avgMs)
}

if ($paint.Code -ne 0 -or -not (Test-Path $shot)) {
    Check 'paint: rAF mutation reaches the frame' $false ("probe exit {0} shot={1}" -f $paint.Code, (Test-Path $shot))
} else {
    # rgb(30,180,60) = 1eb43c, inside the 240x140 box at the viewport origin.
    $pixels = & python $pixelCheck $shot '100,60,1eb43c' --tol 12 2>&1
    Check 'paint: rAF mutation reaches the frame' ($LASTEXITCODE -eq 0) (($pixels -split "`n" | Select-Object -Last 4) -join "`n")
}

Remove-TestRun $run $failures
if ($failures -gt 0) {
    Write-Host "`nRAF CHECKS FAILED ($failures)"
    exit 1
}

Write-Host "`nALL RAF CHECKS PASSED"
exit 0