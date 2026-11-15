# tools/run_form_control_tests.ps1
#
# Regression for form controls whose renderer has work to do while the parser
# is still building the tree. Right now that means the range input:
#
#   * tools/pages/form/slider_attach_parse.html mirrors the shape that crashed
#     (hist-lessons R198): a page <style> with flex rows, a few sections, then
#     `<input type=range>` inside a flex row. While parsing, the slider's
#     renderer is attached before the style selector has been rebuilt, so the
#     element's first style differs from the real one. Anything that forces a
#     layout from attach() (RenderSlider::updateFromElement() used to) makes the
#     first layout detach/re-attach that subtree; the renderer running the
#     attach is freed and the following value()/trackSize() reads freed memory.
#     Pre-fix this page AVs 4/4; the probe exit code is the assertion.
#   * the same page's eval also checks that the two sliders really laid out
#     (width 220 from the inline style), that a value above max is clamped to
#     "10" once layout runs, and that a slider created by script still lands in
#     the tree with its value normalized.
#
# No external dependency; expected wall time ~2 s.
#
# Usage:
#   pwsh -File tools/run_form_control_tests.ps1
#   pwsh -File tools/run_form_control_tests.ps1 -BuildDir build-zig-native

param(
    [string]$BuildDir = 'build-zig-native'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root $BuildDir
$exe = Join-Path $build 'agave_shell.exe'
$page = Join-Path $root 'tools/pages/form/slider_attach_parse.html'

foreach ($p in @($exe, $page)) {
    if (-not (Test-Path $p)) { throw "not found: $p" }
}

Import-Module (Join-Path $PSScriptRoot 'TestParallel.psm1') -Force -DisableNameChecking
$run = New-TestRun -Suite 'form-control'

$failures = 0
$url = "file:///$($page -replace '\\', '/')"

$eval = @'
var out = [];
var anim = document.getElementById('animRange');
var clamp = document.getElementById('clampRange');
var ra = anim.getBoundingClientRect();
out.push('anim_w=' + Math.round(ra.width));
out.push('anim_h=' + Math.round(ra.height));
out.push('anim_val=' + anim.value);
out.push('clamp_val=' + clamp.value);

anim.value = '100';
out.push('set_val=' + anim.value);

var row = document.createElement('div');
row.className = 'row';
document.body.appendChild(row);
/* Attributes on purpose: the HTML5 min/max/step IDL properties are not
 * implemented yet (registered in issues/INDEX.md), so `dyn.min = '0'` would
 * only create a JS expando. */
var dyn = document.createElement('input');
dyn.setAttribute('type', 'range');
dyn.setAttribute('id', 'dynRange');
dyn.setAttribute('min', '0');
dyn.setAttribute('max', '10');
dyn.setAttribute('value', '99');
row.appendChild(dyn);
var dr = dyn.getBoundingClientRect();
out.push('dyn_w=' + Math.round(dr.width));
out.push('dyn_val=' + dyn.value);
probeExit(out.join(' '));
'@

$job = Start-TestProbe -Run $run -Name 'slider-attach-parse' -Url $url `
    -Eval $eval -Wait 700 -Settle 300 -Timeout 30000
$probe = Complete-TestProbe -Job $job

$out = $probe.Text
$checks = @(
    @{ Name = 'loads without crashing'; Pass = ($probe.Code -eq 0); Detail = "exit=$($probe.Code)" },
    @{ Name = 'slider laid out (220px wide)'; Pass = ($out -match 'anim_w=220'); Detail = 'anim_w=220' },
    @{ Name = 'slider has a box height'; Pass = ($out -match 'anim_h=([1-9][0-9]*)'); Detail = 'anim_h>0' },
    @{ Name = 'value attribute parsed'; Pass = ($out -match 'anim_val=0'); Detail = 'anim_val=0' },
    @{ Name = 'value above max is clamped'; Pass = ($out -match 'clamp_val=10'); Detail = 'clamp_val=10' },
    @{ Name = 'runtime value set survives layout'; Pass = ($out -match 'set_val=100'); Detail = 'set_val=100' },
    @{ Name = 'script-created slider lays out'; Pass = ($out -match 'dyn_w=([1-9][0-9]*)'); Detail = 'dyn_w>0' },
    @{ Name = 'script-created slider value clamped'; Pass = ($out -match 'dyn_val=10'); Detail = 'dyn_val=10' }
)

foreach ($c in $checks) {
    if ($c.Pass) {
        Write-Host ("PASS  form control: {0}" -f $c.Name)
    } else {
        $failures++
        Write-Host ("FAIL  form control: {0} (wanted {1}; probe exit {2})" -f $c.Name, $c.Detail, $probe.Code)
    }
}

if ($failures -gt 0) {
    Write-Host '--- probe output ---'
    Write-Host $out
}

Remove-TestRun $run $failures

if ($failures -gt 0) {
    Write-Host ("FORM CONTROLS=FAIL ({0})" -f $failures)
    exit 1
}
Write-Host 'FORM CONTROLS=PASS'
exit 0
