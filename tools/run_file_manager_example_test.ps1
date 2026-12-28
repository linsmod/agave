# tools/run_file_manager_example_test.ps1
#
# End-to-end check for the app_host local file-manager example:
#   examples/app_host/file-manager
#
# It prepares a throwaway fixture directory under %TEMP%, starts the real
# agave_app.exe with AGAVE_FM_SELFTEST=1, and waits for the page's
# host-selftest.js report (written via fm:report). This is a GUI-hosted test,
# so (like tools/check_app_host_window.ps1) it stays outside the offline suite.
#
# Usage:
#   pwsh -File tools/run_file_manager_example_test.ps1
#   pwsh -File tools/run_file_manager_example_test.ps1 -Keep
#   pwsh -File tools/run_file_manager_example_test.ps1 -BuildDir build-zig-native
#
# Note: if agave_app.exe inherits a Low Mandatory Level label from the build
# directory, Windows launches it at low integrity and writes outside low-labelled
# directories fail with EPERM/EACCES. This script then labels only its throwaway
# run directory Low so the test remains valid; normal users should launch the
# app from a Medium-integrity directory instead.

param(
    [string]$BuildDir = 'build-zig-native',
    [switch]$Keep,
    [int]$TimeoutSec = 30,
    [switch]$BootOnly,
    [int]$LoadFiles = 1200
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root "$BuildDir\agave_app.exe"
$appDir = Join-Path $root 'examples\app_host\file-manager'
$icacls = Join-Path $env:SystemRoot 'System32\icacls.exe'

if (-not (Test-Path -LiteralPath $exe)) { throw "agave_app.exe not found: $exe" }
if (-not (Test-Path -LiteralPath (Join-Path $appDir 'package.json'))) { throw "example app not found: $appDir" }

$runDir = Join-Path $env:TEMP "agave-file-manager-test-$PID"
if (Test-Path -LiteralPath $runDir) { Remove-Item -LiteralPath $runDir -Recurse -Force }
New-Item -ItemType Directory -Path $runDir -Force | Out-Null

# The repository directory now also carries the native app.manifest.json entry
# (examples/app_host/file-manager/native/). This script keeps exercising the
# legacy Electron/preload entry, so run it from a copy without app.manifest.json.
$legacyAppDir = Join-Path $runDir 'app'
Copy-Item -LiteralPath $appDir -Destination $legacyAppDir -Recurse
Remove-Item -LiteralPath (Join-Path $legacyAppDir 'app.manifest.json') -Force -ErrorAction SilentlyContinue

$fixture = Join-Path $runDir 'root'
New-Item -ItemType Directory -Path $fixture -Force | Out-Null
if ($BootOnly) {
    # 只测首屏加载：根目录塞入大量文件，不创建其余目录结构。
    $payload = New-Object byte[] 64
    for ($i = 0; $i -lt $LoadFiles; $i++) {
        [IO.File]::WriteAllBytes((Join-Path $fixture ("load-{0:D4}.dat" -f $i)), $payload)
    }
} else {
    New-Item -ItemType Directory -Path (Join-Path $fixture 'docs\build\deep') -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $fixture 'media') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $fixture 'docs\build\deep\deep.txt') -Value 'deep' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $fixture 'docs\readme.md') -Value '# readme' -Encoding utf8
    [IO.File]::WriteAllBytes((Join-Path $fixture 'media\logo.bin'), (New-Object byte[] 1024))
    Set-Content -LiteralPath (Join-Path $fixture 'notes.txt') -Value 'notes' -Encoding utf8
    Set-Content -LiteralPath (Join-Path $fixture 'zeta.txt') -Value 'zeta' -Encoding utf8
}

$report = Join-Path $runDir 'report.json'
$diag = Join-Path $runDir 'diag.log'
$stdout = Join-Path $runDir 'app.out.txt'
$stderr = Join-Path $runDir 'app.err.txt'
$userdata = Join-Path $runDir 'userdata'
New-Item -ItemType Directory -Path $userdata -Force | Out-Null

$lowIntegrity = $false
try {
    $aclText = (& $icacls $exe 2>$null) -join "`n"
    $lowIntegrity = ($aclText -match 'Low Mandatory Level')
} catch {}
if ($lowIntegrity) {
    & $icacls $runDir /setintegritylevel '(OI)(CI)Low' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "icacls failed to label $runDir" }
}

$saved = @{}
foreach ($name in @('AGAVE_FM_SELFTEST', 'AGAVE_FM_BOOTPROBE', 'AGAVE_FM_ROOT', 'AGAVE_FM_REPORT', 'AGAVE_FM_DIAG', 'AGB_USERDATA')) {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}

$failed = 0
$proc = $null
try {
    if ($BootOnly) {
        Remove-Item Env:AGAVE_FM_SELFTEST -ErrorAction SilentlyContinue
        $env:AGAVE_FM_BOOTPROBE = '1'
    } else {
        $env:AGAVE_FM_SELFTEST = '1'
        Remove-Item Env:AGAVE_FM_BOOTPROBE -ErrorAction SilentlyContinue
    }
    $env:AGAVE_FM_ROOT = $fixture
    $env:AGAVE_FM_REPORT = $report
    $env:AGAVE_FM_DIAG = $diag
    $env:AGB_USERDATA = $userdata

    Write-Host "run dir : $runDir"
    Write-Host "exe     : $exe$(if ($lowIntegrity) { ' (low integrity; run dir labelled Low)' } else { '' })"
    $argStr = '"{0}"' -f $legacyAppDir
    $proc = Start-Process -FilePath $exe -ArgumentList $argStr -WorkingDirectory $root `
        -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr

    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline -and -not (Test-Path -LiteralPath $report) -and -not $proc.HasExited) {
        Start-Sleep -Milliseconds 200
    }
    # Give the page's delayed hostWindow.close() and report flush time to settle.
    Start-Sleep -Milliseconds 500

    if (-not (Test-Path -LiteralPath $report)) {
        Write-Host "[FAIL] selftest report not produced (exited=$($proc.HasExited))" -ForegroundColor Red
        foreach ($f in @($diag, $stderr)) {
            if (Test-Path -LiteralPath $f) {
                $tail = Get-Content -LiteralPath $f -Tail 20 -ErrorAction SilentlyContinue
                if ($tail) {
                    Write-Host "--- $(Split-Path -Leaf $f) tail ---"
                    $tail | ForEach-Object { Write-Host "      $_" }
                }
            }
        }
        $failed++
    } else {
        $data = Get-Content -LiteralPath $report -Raw -Encoding utf8 | ConvertFrom-Json
        if ($BootOnly) {
            $boot = $data.boot
            if (-not $data.ok) {
                Write-Host '[FAIL] root init failed' -ForegroundColor Red
                $failed++
            } else {
                $uiToRaf = [int]($boot.rafAt - $boot.uiBuiltAt)
                $uiToInitStart = [int]($boot.initStartAt - $boot.uiBuiltAt)
                $initMs = [int]($boot.initDoneAt - $boot.initStartAt)
                $buildMs = [int]($boot.uiBuiltAt - $boot.scriptStartAt)
                Write-Host ("[PASS] boot UI built before root listing: build UI {0}ms, first rAF +{1}ms, initStart +{2}ms, root listing {3}ms" -f $buildMs, $uiToRaf, $uiToInitStart, $initMs)
                Write-Host ("[INFO] root listing {0} files took {1}ms; listRows={2}; title={3}" -f $data.entries, $initMs, $data.view.listRows, $data.view.title)
                if ($boot.rafAt -le 0 -or $boot.rafAt > $boot.initStartAt) {
                    Write-Host '[FAIL] first rAF/init ordering invalid' -ForegroundColor Red; $failed++
                }
                if ($boot.initDoneAt -lt $boot.initStartAt) {
                    Write-Host '[FAIL] root init timing invalid' -ForegroundColor Red; $failed++
                }
                if ($data.entries -lt $LoadFiles) {
                    Write-Host ("[FAIL] entries {0} < expected {1}" -f $data.entries, $LoadFiles) -ForegroundColor Red; $failed++
                }
                $expectedMaxRows = [Math]::Min($LoadFiles, 150)
                if ($expectedMaxRows -lt $LoadFiles) {
                    if ($data.view.listRows -le 0 -or $data.view.listRows -gt $expectedMaxRows) {
                        Write-Host ("[FAIL] rendered rows {0} outside virtual window 1..{1}" -f $data.view.listRows, $expectedMaxRows) -ForegroundColor Red; $failed++
                    }
                    $vc = $data.virtualCheck
                    if (-not $vc) {
                        Write-Host '[FAIL] virtual window check missing' -ForegroundColor Red; $failed++
                    } else {
                        if ($vc.listBottomRows -le 0 -or $vc.listBottomRows -gt $expectedMaxRows -or $vc.listLastId -ne $vc.expectedLastId) {
                            Write-Host ("[FAIL] virtual list scroll check: rows={0} lastId={1} expected={2}" -f $vc.listBottomRows, $vc.listLastId, $vc.expectedLastId) -ForegroundColor Red; $failed++
                        }
                        if ($vc.listScrollAfter -ne $vc.listScrollSet) {
                            Write-Host ("[FAIL] virtual list scroll position reset: set={0} after={1}" -f $vc.listScrollSet, $vc.listScrollAfter) -ForegroundColor Red; $failed++
                        }
                        if ($vc.gridScrollAfter -ne $vc.gridScrollSet) {
                            Write-Host ("[FAIL] virtual grid scroll position reset: set={0} after={1}" -f $vc.gridScrollSet, $vc.gridScrollAfter) -ForegroundColor Red; $failed++
                        }
                        if ($vc.gridScrollEvents -ne 1) {
                            Write-Host ("[FAIL] virtual grid scroll events: got={0} expected=1" -f $vc.gridScrollEvents) -ForegroundColor Red; $failed++
                        }
                        if ($vc.gridCells -le 0 -or $vc.gridCells -gt $expectedMaxRows -or $vc.gridBottomCells -le 0 -or $vc.gridBottomCells -gt $expectedMaxRows -or $vc.gridLastId -ne $vc.expectedLastId) {
                            Write-Host ("[FAIL] virtual grid scroll check: cells={0} bottom={1} lastId={2} expected={3}" -f $vc.gridCells, $vc.gridBottomCells, $vc.gridLastId, $vc.expectedLastId) -ForegroundColor Red; $failed++
                        } else {
                            Write-Host ("[INFO] virtual window ok: listRows={0}, listAtBottom={1}, gridCells={2}, gridAtBottom={3}" -f $vc.listRows, $vc.listBottomRows, $vc.gridCells, $vc.gridBottomCells)
                        }
                    }
                } elseif ($data.view.listRows -ne $LoadFiles) {
                    Write-Host ("[FAIL] rendered rows {0} != expected {1}" -f $data.view.listRows, $LoadFiles) -ForegroundColor Red; $failed++
                }
            }
        } else {
        foreach ($c in @($data.checks)) {
            if ($c.ok) {
                Write-Host ("[PASS] {0}" -f $c.name)
            } else {
                Write-Host ("[FAIL] {0} :: {1}" -f $c.name, $c.detail) -ForegroundColor Red
                $failed++
            }
        }
        if (-not $data.ok) { $failed++ }
        Write-Host ("{0}/{1} checks passed (rootName={2})" -f $data.passed, $data.total, $data.rootName)
        }
    }
} finally {
    if ($proc -and -not $proc.HasExited) {
        try { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } catch {}
        Start-Sleep -Milliseconds 200
    }
    foreach ($name in $saved.Keys) {
        if ($null -eq $saved[$name]) { Remove-Item "Env:$name" -ErrorAction SilentlyContinue }
        else { [Environment]::SetEnvironmentVariable($name, $saved[$name], 'Process') }
    }
    if (-not $Keep -and (Test-Path -LiteralPath $runDir)) {
        try { Remove-Item -LiteralPath $runDir -Recurse -Force -ErrorAction SilentlyContinue } catch {}
    } elseif ($Keep) {
        Write-Host "kept run dir: $runDir"
    }
}

if ($failed -gt 0) {
    Write-Host "FAILED ($failed)" -ForegroundColor Red
    exit 1
}
Write-Host 'file-manager app_host example checks passed' -ForegroundColor Green
exit 0