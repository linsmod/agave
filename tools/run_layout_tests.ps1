<#
.SYNOPSIS
  One-command layout regression: agave vs headless Chrome on every page under
  tools/pages/layout, plus the transform-repaint pixel test.

.DESCRIPTION
  Two kinds of check, both mechanical:

    * geometry  - tools/layout_diff.py runs the same lib_measure.js in agave and
                  in headless Chrome (viewport pinned to 1085x800) and diffs
                  every data-case rect + computed property. Its agave probes run
                  in a small pool while Chrome measures the same pages.
    * pixels    - transform_repaint.html changes a transform from a page timer,
                  the probe screenshots the partial repaint, and pixel_check.py
                  asserts where the transformed boxes actually landed.
    * resize    - resize_probe.html is resized from 1100x800 to 500x400 through
                  the probe (real WM_SIZE path); the check asserts that vw/vh,
                  calc(100vw ...), @media breakpoints and the resize event all
                  follow the new viewport.
    * zoom      - the same page at --zoom 125: 100vw/50vh/calc are CSS pixels,
                  so they shrink with innerWidth instead of the device pixels.
    * cssom     - document.styleSheets / cssRules / <style>.sheet, including a
                  @media rule, @font-face, @page, CSS.supports('selector(...)')
                  and <style> elements added after load (in body and in <html>).
    * flexom    - getComputedStyle(el).flex / .flexGrow / .flexShrink /
                  .flexBasis, compared with the strings headless Chrome reports
                  for the same page (cap_flex_cssom.html, R115).
    * shot      - the probe's capture path: --shot writes PNG itself and
                  --shot-rect crops in client pixels (shot_rect.html).
    * lifecycle - document.readyState is loading/interactive/complete as the
                  parser advances, and document.body is null (not undefined)
                  until <body> exists - the branch bilibili's log-reporter
                  takes when it decides whether to wait for DOMContentLoaded.
    * regress  - 2026-12-24/25 WebCore fixes: flex/grid/inset geometry pages
                  (auto-collected from tools/pages/layout), classList.toggle
                  force + inline SVG + textContent/innerHTML reuse eval,
                  transform hit-test + :focus-within report, hover cursor
                  styles via real WM_MOUSEMOVE, SVG subpath/layer-transform
                  and canvas gradient pixels, partial-repaint pixels and
                  AGB_DIRTY_LOG clip accounting for a small DOM update.
                  2026-12-26 Session Explorer compatibility suite
                  (tools/pages/compat_css_fetch.html): fetch(URL), shadow
                  :host cascade, runtime calc(var()), dvh/svh/lvh,
                  color-mix(), :focus-visible, CSS.supports.

  Everything runs in parallel: geometry (its own bounded probe pool + one
  Chrome) starts first, then all pixel/JS probes are launched together, each
  with its own profile/cwd. Expected wall time: ~8 s.

  Exit code is the verdict: 0 all green, 1 any failure.

.EXAMPLE
  pwsh -File tools/run_layout_tests.ps1
#>
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
Push-Location $root

try {
    Import-Module (Join-Path $PSScriptRoot 'TestParallel.psm1') -Force -DisableNameChecking
    $run = New-TestRun -Suite 'layout'
    $shotDir = Join-Path $run.Dir 'shots'
    New-Item -ItemType Directory -Force -Path $shotDir | Out-Null
    $pixel = Join-Path $root 'tools/pixel_check.py'
    $fontAa = Join-Path $root 'tools/font_aa_check.py'

    # scrollbar_hidden.html has no data-case elements on purpose: hiding the
    # scrollbar changes the viewport width, which cannot be compared against
    # Chrome's fixed emulation. It is asserted by the dedicated check below.
    $pages = Get-ChildItem 'tools/pages/layout' -Filter '*.html' |
             Where-Object { $_.Name -notin @('scrollbar_hidden.html', 'scrollbar_style.html', 'scroll_flex_preserve.html', 'scroll_flex_row_preserve.html', 'grid_shrink.html', 'grid_autofill_scale.html', 'grid_areas.html') } |
             Sort-Object Name |
             ForEach-Object { 'tools/pages/layout/' + $_.Name }
    if (-not $pages) { throw 'no layout pages found' }

    $failed = 0

    # Geometry diffs headless Chrome over CDP, which needs Python's websockets
    # package. The default `python` on some Windows shells is a minimal sandbox
    # interpreter without site-packages, so pick the first candidate that can
    # import it (override with AGAVE_PYTHON).
    function Find-PythonWithWebsockets {
        $candidates = @()
        if ($env:AGAVE_PYTHON) { $candidates += ,@($env:AGAVE_PYTHON) }
        $candidates += ,@('python')
        $candidates += ,@('py', '-3.10')
        $candidates += ,@('py', '-3')
        $candidates += ,@('py')
        foreach ($cand in $candidates) {
            $exe = $cand[0]
            $pre = @($cand | Select-Object -Skip 1)
            try {
                $out = & $exe @pre -c "import sys, websockets; print(sys.executable)" 2>$null
                if ($LASTEXITCODE -eq 0 -and $out) {
                    $line = @($out)[0].Trim()
                    if ($line -and (Test-Path $line)) { return $line }
                }
            } catch { }
        }
        return $null
    }
    $pyExe = Find-PythonWithWebsockets
    if (-not $pyExe) {
        throw "layout geometry needs Python with 'websockets' (pip install -r tools/requirements.txt); set AGAVE_PYTHON to a suitable python.exe"
    }

    # ---- geometry starts now, the probe pool runs underneath -------------
    Write-Host ('== geometry (' + $pages.Count + ' pages)')
    # Geometry's own stdout/stderr are large; %TEMP% avoids the workspace
    # write filter that makes redirect files slow (the probes themselves keep
    # their profiles/shots in the build tree).
    $geomLog = Join-Path ([IO.Path]::GetTempPath()) ('agb-layout-geom-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Force -Path $geomLog | Out-Null
    $geomOut = Join-Path $geomLog 'geometry.txt'
    $geomErr = Join-Path $geomLog 'geometry.err.txt'
    $geomArgs = @('tools/layout_diff.py') + @($pages)
    $geom = Start-Process -FilePath $pyExe -NoNewWindow -PassThru `
        -ArgumentList ($geomArgs -join ' ') `
        -RedirectStandardOutput $geomOut -RedirectStandardError $geomErr

    # ---- probe cases ------------------------------------------------------
    $jobs = @{}
    $shots = @{}
    $probeTimeout = 30000

    function Start-ShotCase {
        param([string]$Name, [string]$Url, [int]$Wait, [int]$Settle, [string[]]$Extra, [string]$File)

        $shot = Join-Path $shotDir $File
        Remove-Item $shot -ErrorAction SilentlyContinue
        $raw = @('--probe', $Url, '--wait', "$Wait", '--settle', "$Settle",
                 '--timeout', "$probeTimeout", '--shot', $shot) + $Extra
        $script:shots[$Name] = $shot
        $script:jobs[$Name] = Start-TestProbe -Run $run -Name $Name -RawArgs $raw
    }

    function Start-EvalCase {
        param([string]$Name, [string]$Url, [string]$EvalFile, [int]$Wait, [int]$Settle, [string[]]$Extra = @())

        $script:jobs[$Name] = Start-TestProbe -Run $run -Name $Name -Url $Url -EvalFile $EvalFile `
            -Wait $Wait -Settle $Settle -Timeout $probeTimeout -Extra $Extra
    }

    $pageUrl = { param($rel) 'file:///' + ((Join-Path $root $rel) -replace '\\', '/') }

    $url = & $pageUrl 'tools/pages/layout/transform_repaint.html'
    Start-ShotCase 'transform_repaint' $url 1500 100 @() 'transform_repaint.bmp'

    $url = & $pageUrl 'tools/pages/layout/transform_text.html'
    Start-ShotCase 'transform_text' $url 1200 100 @() 'transform_text.bmp'

    $url = & $pageUrl 'tools/pages/font_antialias.html'
    Start-ShotCase 'font_antialias' $url 800 300 @() 'font_antialias.png'

    $url = & $pageUrl 'tools/pages/layout/background_paint.html'
    Start-ShotCase 'background_paint' $url 1200 200 @() 'background.bmp'

    $url = & $pageUrl 'tools/pages/layout/background_layers.html'
    Start-ShotCase 'background_layers' $url 800 200 @() 'background_layers.png'
    Start-EvalCase 'background_layers_computed' $url (Join-Path $root 'tools/pages/layout/check_background_layers.js') 600 200

    # R195: a later `background: <color>` (or an invalid gradient) must reset the
    # image layer, gradient included.
    $url = & $pageUrl 'tools/pages/css_background_override.html'
    Start-EvalCase 'background_override' $url (Join-Path $root 'tools/pages/check_background_override.js') 500 150

    $url = & $pageUrl 'tools/pages/layout/shadow_repaint.html'
    Start-ShotCase 'shadow_repaint' $url 2500 300 @() 'shadow_repaint.png'

    $url = & $pageUrl 'tools/pages/layout/border_radius.html'
    Start-ShotCase 'border_radius' $url 1000 100 @() 'radius.bmp'

    $url = & $pageUrl 'tools/pages/layout/fieldset_legend.html'
    Start-ShotCase 'fieldset_legend' $url 1000 100 @() 'fieldset.bmp'

    $selectUrl = & $pageUrl 'tools/pages/form_select.html'
    Start-ShotCase 'select_menu' $selectUrl 500 300 @('--click', '30,28') 'select.bmp'

    $js = Join-Path $root 'tools/pages/check_form_select.js'
    $wantKeys = 'v=two;i=1;n=3;t=Three;type=select-one;log=change=two idx=1'
    $jobs['select_keys'] = Start-TestProbe -Run $run -Name 'select_keys' `
        -RawArgs @('--probe', $selectUrl, '--click', '30,28', '--keys', '{down}{enter}',
                   '--eval-file', $js, '--wait', '400', '--settle', '300', '--timeout', "$probeTimeout")

    $wantMouse = 'v=three;i=2;n=3;t=Three;type=select-one;log=change=three idx=2'
    $jobs['select_mouse'] = Start-TestProbe -Run $run -Name 'select_mouse' `
        -RawArgs @('--probe', $selectUrl, '--click', '30,28', '--click', '30,79',
                   '--eval-file', $js, '--wait', '400', '--settle', '300', '--timeout', "$probeTimeout")

    $url = & $pageUrl 'tools/pages/shot_rect.html'
    Start-ShotCase 'shot_full' $url 800 100 @() 'shot_full.png'
    $shotFull = $shots['shot_full']
    Start-ShotCase 'shot_crop' $url 800 100 @('--shot-rect', '0,50,200,100') 'shot_rect.png'

    $url = & $pageUrl 'tools/pages/layout/custom_props.html'
    Start-EvalCase 'custom_props' $url (Join-Path $root 'tools/pages/layout/check_custom_props.js') 700 200

    $url = & $pageUrl 'tools/pages/layout/scrollbar_hidden.html'
    Start-EvalCase 'scrollbar_hidden' $url (Join-Path $root 'tools/pages/layout/check_scrollbar_hidden.js') 700 200

    $url = & $pageUrl 'tools/pages/layout/scrollbar_style.html'
    Start-ShotCase 'scrollbar_style' $url 800 200 @() 'scrollbar_style.png'

    # Flex measurement must not clamp a flex:1 1 auto overflow:auto item's
    # scroll offset to 0 when its content height changes.
    $url = & $pageUrl 'tools/pages/layout/scroll_flex_preserve.html'
    Start-EvalCase 'scroll_flex_preserve' $url (Join-Path $root 'tools/pages/layout/check_scroll_flex_preserve.js') 600 200

    # Row flex measurement must likewise preserve a flex:1 1 auto scroller's
    # scrollLeft when its content width changes.
    $url = & $pageUrl 'tools/pages/layout/scroll_flex_row_preserve.html'
    Start-EvalCase 'scroll_flex_row_preserve' $url (Join-Path $root 'tools/pages/layout/check_scroll_flex_row_preserve.js') 600 200

    # Auto-height grid must shrink when children are removed; the old flow
    # reused the previous height as a definite height and stretched rows.
    $url = & $pageUrl 'tools/pages/layout/grid_shrink.html'
    Start-EvalCase 'grid_shrink' $url (Join-Path $root 'tools/pages/layout/check_grid_shrink.js') 700 150

    # auto-fill/minmax track sizes are CSS pixels and must follow effective
    # zoom, otherwise 1x-sized tracks over-fill the layout box at 150% DPI.
    $url = & $pageUrl 'tools/pages/layout/grid_autofill_scale.html'
    Start-EvalCase 'grid_autofill_scale' $url (Join-Path $root 'tools/pages/layout/check_grid_autofill_scale.js') 600 150 @('--device-scale', '150')

    # Named grid areas place items into the grid-template-areas matrix and
    # grid-template-rows px/fr/auto tracks size the rows.
    $url = & $pageUrl 'tools/pages/layout/grid_areas.html'
    Start-EvalCase 'grid_areas' $url (Join-Path $root 'tools/pages/layout/check_grid_areas.js') 700 150

    $resizeUrl = & $pageUrl 'tools/pages/resize/resize_probe.html'
    Start-EvalCase 'resize' $resizeUrl (Join-Path $root 'tools/pages/resize/check_resize.js') 1200 200 @('--resize', '500x400')
    Start-EvalCase 'zoom' $resizeUrl (Join-Path $root 'tools/pages/resize/check_resize.js') 1000 200 @('--zoom', '125')

    $url = & $pageUrl 'tools/pages/cap_cssom.html'
    Start-EvalCase 'cssom' $url (Join-Path $root 'tools/pages/check_cssom.js') 500 200

    $url = & $pageUrl 'tools/pages/cap_computed.html'
    Start-EvalCase 'computed' $url (Join-Path $root 'tools/pages/check_computed.js') 500 200

    $url = & $pageUrl 'tools/pages/cap_flex_cssom.html'
    Start-EvalCase 'flexom' $url (Join-Path $root 'tools/pages/check_flex_cssom.js') 500 200

    $url = & $pageUrl 'tools/pages/cap_lifecycle.html'
    Start-EvalCase 'lifecycle' $url (Join-Path $root 'tools/pages/check_lifecycle.js') 500 200

    # R214: Session Explorer compatibility gaps - fetch(URL), shadow :host
    # cascade, runtime calc(var()), dvh/svh/lvh, color-mix(), :focus-visible,
    # CSS.supports accuracy.
    $url = & $pageUrl 'tools/pages/compat_css_fetch.html'
    Start-EvalCase 'compat_css_fetch' $url (Join-Path $root 'tools/pages/check_compat_css_fetch.js') 600 200

    # ---- 2026-12-24/25 WebCore regression probes --------------------------
    $url = & $pageUrl 'tools/pages/webcore_regress.html'
    Start-EvalCase 'webcore_regress' $url (Join-Path $root 'tools/pages/check_webcore_regress.js') 600 200

    $url = & $pageUrl 'tools/pages/layout/svg_subpath.html'
    Start-ShotCase 'svg_subpath' $url 700 100 @() 'svg_subpath.png'

    $url = & $pageUrl 'tools/pages/layout/svg_layer_transform.html'
    Start-ShotCase 'svg_layer_transform' $url 1000 150 @() 'svg_layer_transform.png'

    $url = & $pageUrl 'tools/pages/layout/canvas_gradient.html'
    Start-ShotCase 'canvas_gradient' $url 700 150 @() 'canvas_gradient.png'

    $url = & $pageUrl 'tools/pages/layout/repaint_dirty.html'
    Start-ShotCase 'repaint_dirty' $url 1000 200 @() 'repaint_dirty.png'

    $url = & $pageUrl 'tools/pages/layout/flex_repaint.html'
    Start-ShotCase 'flex_repaint' $url 1000 200 @() 'flex_repaint.png'

    # Real clicks on the transformed box + the focus-within input; the eval
    # file reports elementFromPoint, click targets and computed colors.
    $url = & $pageUrl 'tools/pages/interaction_regress.html'
    $interactionJs = Join-Path $root 'tools/pages/check_interaction.js'
    $jobs['interaction'] = Start-TestProbe -Run $run -Name 'interaction' `
        -RawArgs @('--probe', $url, '--click', '150,15', '--click', '60,120',
                   '--eval-file', $interactionJs, '--wait', '700', '--settle', '300',
                   '--timeout', "$probeTimeout")

    # Hover cursor styles: --move posts real WM_MOUSEMOVE messages at each
    # point (text over #search, hand over #hand, default over the body).
    $jobs['cursor_styles'] = Start-TestProbe -Run $run -Name 'cursor_styles' `
        -RawArgs @('--probe', $url, '--wait', '900', '--settle', '300',
                   '--timeout', "$probeTimeout",
                   '--move', '150,15', '--move', '30,60', '--move', '400,300') `
        -Env @{ AGB_CURSOR_DEBUG = '1' }

    # Dirty clip accounting for the partial-repaint page (no wall-clock bound).
    $url = & $pageUrl 'tools/pages/layout/repaint_dirty.html'
    $jobs['dirty_log'] = Start-TestProbe -Run $run -Name 'dirty_log' -Url $url `
        -Wait 1200 -Settle 200 -Timeout $probeTimeout -Env @{ AGB_DIRTY_LOG = '1' }

    # ---- collect (each wait blocks on a probe that is already running) -----
    $res = @{}
    foreach ($name in @($jobs.Keys)) {
        $res[$name] = Complete-TestProbe -Job $jobs[$name]
    }

    function Check {
        param([string]$Name, [bool]$Ok, [string]$Detail)

        if ($Ok) {
            Write-Host ("PASS  {0}" -f $Name)
        } else {
            $script:failed++
            Write-Host ("FAIL  {0}" -f $Name)
            if ($Detail) { $Detail -split "`n" | Select-Object -First 6 | ForEach-Object { Write-Host ("      " + $_.TrimEnd()) } }
        }
    }

    function Test-Pixels {
        param([string]$Shot, [string[]]$Specs)

        if (-not (Test-Path $Shot)) { return @{ Ok = $false; Out = "no capture: $Shot" } }
        $out = (& python $pixel $Shot @Specs 2>&1) -join "`n"
        return @{ Ok = ($LASTEXITCODE -eq 0); Out = $out }
    }

    function Pixel-Check {
        param([string]$Name, [string]$Shot, [string[]]$Specs)

        $r = Test-Pixels $Shot $Specs
        Check $Name $r.Ok $r.Out
    }

    function Needles {
        param([string]$Name, $Result, [string[]]$Want, [string]$Forbid = '')

        if ($Result.Code -ne 0) { Check $Name $false ("probe exit {0}: {1}" -f $Result.Code, $Result.Text); return }
        $missing = @()
        foreach ($needle in $Want) {
            if ($Result.Text -notmatch [regex]::Escape($needle)) { $missing += $needle }
        }
        $bad = $missing.Count -gt 0
        if ($Forbid -and $Result.Text -match $Forbid) { $bad = $true; $missing += "forbidden /$Forbid/" }
        $detail = if ($bad) { 'missing: ' + ($missing -join ', ') } else { '' }
        Check $Name (-not $bad) $detail
    }

    function Get-PngSize([string]$Path) {
        $b = [System.IO.File]::ReadAllBytes($Path)
        $w = ([int]$b[16] -shl 24) -bor ([int]$b[17] -shl 16) -bor ([int]$b[18] -shl 8) -bor [int]$b[19]
        $h = ([int]$b[20] -shl 24) -bor ([int]$b[21] -shl 16) -bor ([int]$b[22] -shl 8) -bor [int]$b[23]
        return "${w}x${h}"
    }

    # ---- pixel groups -----------------------------------------------------
    Pixel-Check 'transform repaint' $shots['transform_repaint'] @(
        '250,150,ff0000', '450,150,ffffff', '160,330,0000ff', '105,305,ffffff', '300,350,ffffff')

    Pixel-Check 'transform text' $shots['transform_text'] @(
        '8,8,204080', '20,120,204080', '120,20,ffffff',
        '0,0,55,139,ffffff,400', '0,40,55,59,ffffff,170', '280,20,360,100,000000,600')

    $png = $shots['font_antialias']
    if (Test-Path $png) {
        $out = (& python $fontAa $png 0,0,420,100 --min-mid 500 2>&1) -join "`n"
        Check 'font antialiasing' ($LASTEXITCODE -eq 0) $out
    } else {
        Check 'font antialiasing' $false 'no capture'
    }

    Pixel-Check 'background paint' $shots['background_paint'] @(
        '5,5,ff0000', '95,95,ff0000', '130,5,ff0000', '175,55,ff0000',
        '205,5,ff0000', '235,35,ff0000', '5,125,ff0000', '95,215,ff0000',
        '125,125,ff0000', '215,215,ff0000', '250,130,ff0000', '50,300,ffffff')

    Pixel-Check 'background layers' $shots['background_layers'] @(
        '22,60,ff0000', '324,60,0000ff', '170,22,7f0080', '170,60,ffffff',
        '80,137,00ff00', '80,130,ffffff', '80,170,ffffff',
        '26,246,200,290,a9a9a9,15')

    # Repainting the input 40 times must not darken its translucent shadow:
    # the two identical boxes must have the same shadow pixels.
    Pixel-Check 'shadow repaint' $shots['shadow_repaint'] @(
        '240,90,d7d7d7', '240,220,e6e6e6', '240,225,ededed')

    Pixel-Check 'border radius' $shots['border_radius'] @(
        '21,21,ffffff', '120,44,f9fafb', '21,89,ffffff', '120,111,f9fafb',
        '20,111,d0d5dd', '20,180,000000', '120,180,3964fe')

    Pixel-Check 'fieldset legend' $shots['fieldset_legend'] @(
        '500,28,000000', '500,29,000000', '500,40,ffffff', '500,10,ffffff')

    # 7aa887a/7aa887a-adjacent fixes: SVG subpaths appended to one path and
    # nested transform layers must keep every segment after a partial repaint.
    Pixel-Check 'svg subpath append' $shots['svg_subpath'] @(
        '16,16,ff0000', '34,34,ff0000', '16,34,ff0000', '34,16,ff0000', '25,25,ff0000',
        '25,40,ffffff', '25,48,ffffff', '5,25,ffffff')

    Pixel-Check 'svg layer transform' $shots['svg_layer_transform'] @(
        '172,22,ff0000', '180,30,ff0000', '205,30,ff0000',
        '162,30,ffffff', '215,30,ffffff', '225,30,ffffff', '130,30,ffffff')

    # 7d440ee: gradient fillStyle/strokeStyle on canvas (fillRect, radial,
    # path fill, gradient stroke, explicit stop offsets).
    Pixel-Check 'canvas gradient' $shots['canvas_gradient'] @(
        '5,10,f1000d', '50,20,7f007f', '95,20,0c00f2',
        '165,20,00fa04', '180,20,007c82', '132,5,0001fd',
        '50,75,7f007f', '95,75,0c00f2',
        '127,70,e70017', '160,70,7f007f', '190,70,1f00df', '160,62,ffffff', '160,78,ffffff',
        '5,110,ba4400', '20,110,00fd01', '50,110,009e60', '95,110,0010ee')

    # b6abc4e / 60c704e: overlap + overflow clip + transform partial repaint.
    Pixel-Check 'partial repaint' $shots['repaint_dirty'] @(
        '75,75,ff0000', '125,100,00ff00', '125,130,00ff00',
        '75,125,ffffff', '260,40,ffffff', '30,130,ffffff', '240,130,ffffff',
        '175,60,eeeeee', '160,40,eeeeee', '200,60,0000ff',
        '83,130,ff00ff', '100,130,ff00ff')

    # 16f274d / b6abc4e: a flex item shrinking after first paint clears its
    # old red band instead of leaving stale pixels.
    Pixel-Check 'flex shrink repaint' $shots['flex_repaint'] @(
        '10,10,ff0000', '38,10,ff0000',
        '50,10,ffffff', '100,10,ffffff', '150,10,ffffff', '250,10,ffffff')

    # The menu's paint and the two property routes depend on the engine having
    # laid the popup out before the next input; a loaded machine can miss that
    # window. Each one gets one clean rerun after the rest of the suite is done.
    $menuShot = $shots['select_menu']
    $menuPixels = @('30,40,9db7cf', '60,45,9db7cf', '20,45,a0a0a0', '130,60,ffffff', '60,82,a0a0a0', '5,5,ffffff')
    $menu = Test-Pixels $menuShot $menuPixels
    if (-not $menu.Ok) {
        Remove-Item $menuShot -ErrorAction SilentlyContinue
        Start-ShotCase 'select_menu_retry' $selectUrl 500 300 @('--click', '30,28') 'select_retry.bmp'
        $null = Complete-TestProbe -Job $jobs['select_menu_retry']
        $menu = Test-Pixels $shots['select_menu_retry'] $menuPixels
    }
    Check 'select menu paint' $menu.Ok $menu.Out

    # <select> property routes: keyboard and mouse. The mouse route posts two
    # clicks; under a loaded machine their spacing can fall outside the
    # double-click window.
    $keys = $res['select_keys']
    if ($keys.Text -notmatch [regex]::Escape($wantKeys)) {
        $keys = Complete-TestProbe -Job (Start-TestProbe -Run $run -Name 'select_keys' `
            -RawArgs @('--probe', $selectUrl, '--click', '30,28', '--keys', '{down}{enter}',
                       '--eval-file', $js, '--wait', '400', '--settle', '300', '--timeout', "$probeTimeout"))
    }
    Check 'select keys' ($keys.Text -match [regex]::Escape($wantKeys)) $keys.Text

    $mouse = $res['select_mouse']
    if ($mouse.Text -notmatch [regex]::Escape($wantMouse)) {
        $mouse = Complete-TestProbe -Job (Start-TestProbe -Run $run -Name 'select_mouse' `
            -RawArgs @('--probe', $selectUrl, '--click', '30,28', '--click', '30,79',
                       '--eval-file', $js, '--wait', '400', '--settle', '300', '--timeout', "$probeTimeout"))
    }
    Check 'select mouse' ($mouse.Text -match [regex]::Escape($wantMouse)) $mouse.Text

    # ---- shot path --------------------------------------------------------
    $fullShot = $shots['shot_full']
    if (-not (Test-Path $fullShot)) {
        Check 'shot png' $false 'no capture'
    } else {
        $size = Get-PngSize $fullShot
        if ($size -ne '1100x800') { Check 'shot png' $false "size $size, want 1100x800" }
        else { Pixel-Check 'shot png' $fullShot @('10,10,c02020', '10,150,2050c0', '500,500,ffffff') }
    }

    $cropShot = $shots['shot_crop']
    if (-not (Test-Path $cropShot)) {
        Check 'shot rect' $false 'no capture'
    } else {
        $size = Get-PngSize $cropShot
        if ($size -ne '200x100') { Check 'shot rect' $false "size $size, want 200x100" }
        else { Pixel-Check 'shot rect' $cropShot @('10,10,c02020', '10,49,c02020', '10,50,2050c0', '10,90,2050c0', '199,0,c02020') }
    }

    # ---- JS groups --------------------------------------------------------
    Needles 'custom properties' $res['custom_props'] @(
        'sheetTint=rgb(1, 2, 3)', 'sheetPad=4px 8px', 'inlineOwn=rgb(1, 2, 3)',
        'inlineCssText=[--mine: rgb(1, 2, 3); ]', 'inlineColor=rgb(1, 2, 3)',
        'chainedColor=rgb(1, 2, 3)', 'removed=[var(--tint)]', 'afterRemove=[]')

    Needles 'scrollbar hidden' $res['scrollbar_hidden'] @(
        'client=1100x800 inner=1100x800', 'doc scroll=1100', 'full width=1100',
        'box clientWidth=300 offsetWidth=300')

    # Chrome-style default scrollbar: 15px gutter, #f1f1f1 track, rounded
    # translucent dark pill (#9c9c9c over the track), no 2008 arrow buttons.
    Pixel-Check 'scrollbar style' $shots['scrollbar_style'] @(
        '1086,20,f1f1f1', '1092,100,9c9c9c', '1092,7,9c9c9c', '1092,790,9c9c9c',
        '267,40,f1f1f1', '273,40,9c9c9c', '273,29,9c9c9c',
        '50,193,9c9c9c', '28,193,9c9c9c', '273,193,f1f1f1')

    Needles 'flex scroll position' $res['scroll_flex_preserve'] @(
        'grow:top=600,events=0', 'shrink:top=600,events=0',
        'clamp:top=300,max=300,events=1', 'mid:top=600,events=0')

    Needles 'row flex scroll position' $res['scroll_flex_row_preserve'] @(
        'grow:left=854,events=0', 'shrink:left=854,events=0',
        'clamp:left=354,max=354,events=1', 'mid:left=854,events=0')

    Needles 'grid auto height shrink' $res['grid_shrink'] @(
        'g1=720>384', 'g2=384>192', 'cols=2')

    Needles 'grid auto-fill scale' $res['grid_autofill_scale'] @(
        'dpr=1.5', 'cols=1', 'cellW=192')

    Needles 'grid template areas' $res['grid_areas'] @(
        'top=0,0,600,30', 'left=0,34,100,288', 'center=104,34,412,288',
        'right=520,34,80,288', 'bottom=0,326,600,50', 'status=0,380,600,20',
        'ntop=700,0,200,30', 'ncenter=700,34,200,242', 'nstatus=700,280,200,20')

    Needles 'resize' $res['resize'] @(
        'viewport inner=500x400', 'vwBox=500x200', 'calcBox=400x150',
        'mediaCSS=rgb(200, 30, 40)', 'mediaCSSwide=rgb(40, 30, 20)',
        'mediaCSSrem=rgb(2, 60, 120)', 'mediaCSSremWide=rgb(3, 4, 5)',
        'matchMedia(min-width:20rem)=true', 'matchMedia(min-width:40rem)=false',
        'matchMedia(max-width:600px)=true', 'resizeEvents addEventListener=500x400')

    Needles 'zoom' $res['zoom'] @(
        'viewport inner=880x640', 'vwBox=880x320', 'calcBox=780x270', 'pctBox=440')

    Needles 'cssom' $res['cssom'] @(
        'sheets=3', 'list.item=function', 'sheet0.rules=3',
        'rule0.sel=.a', 'rule0.color=rgb(1, 2, 3)',
        'rule1.ml=7px', 'rule1.prio=important',
        'rule2.media=all and (min-width: 1px)', 'rule2.inner=1',
        'sheet1.fontface=5', 'stylesheet.sheet=3',
        'stylesheet.owner=true', 'identity.list=true',
        'identity.sheet=true', 'insert.index=3', 'insert.length=4',
        'insert.color=rgb(9, 8, 7)', 'delete.length=3',
        'doc.url=string', 'doc.title=cssom',
        'dynamic.sheets=8', 'dynamic.rules=1',
        'bodystyle.sheet=1', 'bodystyle.color=rgb(11, 12, 13)',
        'append-body.sheet=1', 'append-body.color=rgb(21, 22, 23)',
        'append-root.sheet=1', 'append-root.color=rgb(31, 32, 33)',
        'append-root-late=1', 'append-root-late.color=rgb(41, 42, 43)',
        'supports.sel-type=true', 'supports.sel-pseudo=true',
        'supports.sel-attr=true', 'supports.sel-bad=false',
        'page.count=2', 'page.type=6', 'page.selector=:left',
        'page.styleLen=4', 'page.margin=2cm',
        'pct.plain=267', 'pct.calc=267')

    Needles 'computed style' $res['computed'] @(
        'a.margin=ok', 'a.padding=ok', 'a.border=ok',
        'a.borderWidth=ok', 'a.borderTop=ok', 'a.camel=ok',
        'a.styleCamel=ok',
        'b.borderEmpty=ok', 'b.borderWidth=ok',
        'b.borderStyle=ok', 'b.borderColor=ok',
        'c.radius=ok', 'c.background=ok',
        'd.font=ok', 'd.lineHeight=ok',
        'e.listStyle=ok', 'e.overflow=ok', 'e.flex=ok',
        'f.radius=ok', 'g.margin=ok', 'h.overflowXY=ok',
        'i.radius=ok', 'i.tl=ok', 'i.tr=ok',
        'j.outline=ok', 'j.outlineWidth=ok', 'a.outline=ok',
        'l.background=ok', 'l.origin=ok', 'l.clip=ok',
        'named.missing=ok', 'named.minWidth=ok',
        'named.webkitAppearance=ok', 'named.length=ok',
        'named.item=ok', 'spelling.camelEmpty=ok')

    Needles 'background layers computed' $res['background_layers_computed'] @(
        'bg.image=2', 'bg.clip=padding-box, border-box',
        'bg.origin=padding-box, border-box', 'bg.shadowSpread=ok',
        'bg.placeholderAttr=ok', 'bg.dpr=ok')

    # Chrome values (tools/chrome_probe.py on the same page): only c2 keeps a
    # gradient, c4/c5 keep the url(), and the 2011 unprefixed c6 declaration is
    # invalid in Chrome, so the -webkit- form before it stays.
    Needles 'background override cascade' $res['background_override'] @(
        'c1 img=none bg=rgb(247, 14, 14)',
        'c2 img=gradient bg=rgb(247, 14, 14)',
        'c3 img=none bg=rgb(247, 14, 14)',
        'c4 img=url', 'c5 img=url', 'c6 img=gradient')

    Needles 'flex computed' $res['flexom'] @(
        'a.flex=2 3 40px', 'a.grow=2', 'a.shrink=3',
        'a.basis=40px',
        'b.flex=1 1 0%', 'c.flex=1 1 auto',
        'd.flex=0 0 auto', 'e.flex=4 0.5 25%',
        'f.basis=0px', 'g.basis=calc(50% - 4px)',
        'h.basis=33.333%',
        'i.flex=1 1 calc(50% - 4px)',
        'j.flex=0 0 calc(25% + 10px)',
        'gv.shrink=2', 'gv.basis=30px',
        'set.flex=1 7 5px')

    $lc = $res['lifecycle']
    Needles 'DOM lifecycle' $lc @(
        'head:ready=loading', 'head:body=null', 'head:head=HEAD',
        'body:ready=loading', 'body:el=BODY',
        'dcl:ready=interactive', 'dcl:body=BODY',
        'load:ready=complete', 'load:body=BODY',
        'appended=yes') 'branch=WRONG'

    # 60c704e + b6abc4e: classList.toggle(force), inline SVG parsing, and
    # textContent/innerHTML node reuse for per-tick updates.
    Needles 'webcore regressions' $res['webcore_regress'] @(
        'toggle=true,1,false,0,true,1,false,0,true,1,false,0,true,1,false,0,true,1,false,0',
        'toggle-types=boolean,boolean', 'toggle-class=a b x',
        'svg-ns=true', 'svg-viewBox=0 0 40 20', 'svg-par=xMidYMid meet',
        'svg-children=3', 'svg-child-ns=true', 'grp-parent=true', 'grp-ns=true',
        'grp-children=2:p1,r1', 'svg-nesting=true', 'svg-path-d=M0 0H10V10H0Z',
        'svg-c1-ns=true', 'svg-grad=userSpaceOnUse,true,true',
        'after=true,true,true', 'body-svg-children=2:2',
        'sv2-ns=true', 'g2-children=3:p2,r2,c2', 'sv2-nesting=true',
        'after2=true,true,true', 'frag-svg=2,fs,2,2,P,true',
        'tc-change=true,1,updated', 'tc-same=true,1,updated',
        'tc-empty=0,[]', 'tc-fresh=1,fresh',
        'ih-skip=true,2,<span>alpha</span><b>beta</b>', 'ih-change=true,2,gamma')

    # R214: Session Explorer runtime gaps (fetch URL object, shadow :host
    # cascade context order, runtime calc(var()), dvh/svh/lvh, color-mix(),
    # :focus-visible, CSS.supports).
    Needles 'compat css/fetch regressions' $res['compat_css_fetch'] @(
        'host=absolute,1000x600',
        'calcStatic=800px,800x10', 'calcRuntime=700px,700x10',
        'calcOwnStatic=900px', 'calcOwnRuntime=750px',
        'calcChainStatic=400px', 'calcChainRuntime=500px',
        'dvh=true,true,true',
        'cm1=ok', 'cm2=ok', 'cm3Static=ok', 'cm3Runtime=ok', 'cm4=ok',
        'fvStatic=rgb(1, 2, 3),rgb(1, 1, 1)', 'fvBtnFocus=rgb(9, 8, 7)',
        'fvBtnBlur=rgb(1, 2, 3)', 'fvRuleFocus=rgb(2, 3, 4)',
        'supports=true,true,true,true,true,false',
        'fetch=200:hi/200:req')

    # 7aa887a: real clicks + focus-within computed-style checks.
    Needles 'interaction regressions' $res['interaction'] @(
        'search-rect=140,0,120x28', 'hit-left=true', 'hit-right=true', 'hit-out=true',
        'clicks=search:150,15|inner:60,120', 'active=inner',
        'fw-border=rgb(200, 30, 40)', 'fw-bg=rgb(241, 242, 243)',
        'fw-inner=rgb(230, 240, 250)', 'fw-other=rgb(0, 0, 0)',
        'fw-matches=true,true,true,false,true,false', 'fw-qs=true,true,true,true',
        'blur-active=[]', 'blur-border=rgb(10, 20, 30)', 'blur-bg=rgb(250, 250, 250)',
        'blur-inner=rgba(0, 0, 0, 0)', 'blur-other=rgb(0, 0, 0)',
        'blur-matches=false,false,false,false,false,false', 'blur-qs=false,true,false,true',
        'refocus-border=rgb(200, 30, 40)', 'refocus-bg=rgb(241, 242, 243)',
        'refocus-matches=true,true,true,false,true,false', 'refocus-qs=true,true,true,true')

    # 7aa887a: hover cursor styles through real WM_MOUSEMOVE + WM_SETCURSOR.
    $cur = $res['cursor_styles']
    $curText = if ($cur) { [string]$cur.Text } else { '' }
    $scMatches = [regex]::Matches($curText, '\[cursor\] setcursor [^\r\n]*')
    $lastSc = if ($scMatches.Count -gt 0) { $scMatches[$scMatches.Count - 1].Value.Trim() } else { '' }
    $curOk = $cur -and (-not $cur.TimedOut) -and
             ($curText -match '\[cursor\] engine req=ibeam\b') -and
             ($curText -match '\[cursor\] setcursor[^\r\n]* -> ibeam') -and
             ($curText -match '\[cursor\] engine req=hand\b') -and
             ($curText -match '\[cursor\] setcursor[^\r\n]* -> hand') -and
             ($curText -match '\[cursor\] engine req=pointer\b') -and
             ($lastSc -match '-> pointer$')
    $curDetail = if ($curOk) { '' } else { ($curText -split "`r?`n" | Where-Object { $_ -match '\[cursor\]' }) -join "`n" }
    Check 'hover cursor styles' ([bool]$curOk) $curDetail

    # b6abc4e: a small DOM change must only dirty/repaint local clips, not the
    # full 1100x800 viewport (last [dirty] line; no wall-clock assertion).
    $dl = $res['dirty_log']
    $dlText = if ($dl) { [string]$dl.Text } else { '' }
    $dirtyLines = @($dlText -split "`r?`n" | Where-Object { $_ -match '\[dirty\]' })
    $lastDirty = if ($dirtyLines.Count -gt 0) { $dirtyLines[-1] } else { '' }
    $dm = [regex]::Match($lastDirty, 'union=(\d+)x(\d+)@(-?\d+),(-?\d+).*?clips=(\d+) clipsum=(\d+)')
    $dirtyOk = $false
    $dirtyDetail = ''
    if ($dl -and (-not $dl.TimedOut) -and $dm.Success) {
        $uw = [int]$dm.Groups[1].Value
        $uh = [int]$dm.Groups[2].Value
        $clips = [int]$dm.Groups[5].Value
        $clipsum = [int]$dm.Groups[6].Value
        $unionArea = $uw * $uh
        $viewArea = 1100 * 800
        $dirtyOk = ($unionArea -gt 0) -and ($unionArea -le [int]($viewArea * 0.25)) -and
                   ($clips -ge 1) -and ($clipsum -gt 0) -and ($clipsum -le 2 * $unionArea)
        $dirtyDetail = "$lastDirty  (union $unionArea px of view $viewArea, clips $clips, clipsum $clipsum)"
    } else {
        $dirtyDetail = 'no parsable [dirty] line: ' + (($dlText -split "`r?`n" | Select-Object -Last 4) -join ' | ')
    }
    Check 'dirty clip accounting' $dirtyOk $dirtyDetail

    # ---- geometry result --------------------------------------------------
    $geom.WaitForExit()
    $geomText = if (Test-Path $geomOut) { Get-Content $geomOut -Raw } else { '' }
    $geomText += if (Test-Path $geomErr) { Get-Content $geomErr -Raw } else { '' }
    Write-Host $geomText
    if ($geom.ExitCode -ne 0) { $failed++ }

    if ($failed -eq 0) { Remove-Item -Recurse -Force $geomLog -ErrorAction SilentlyContinue }
    Remove-TestRun $run $failed

    if ($failed) {
        Write-Host ('LAYOUT=FAIL (' + $failed + ' check group(s))')
        exit 1
    }
    Write-Host 'LAYOUT=PASS'
    exit 0
}
finally {
    Pop-Location
}
