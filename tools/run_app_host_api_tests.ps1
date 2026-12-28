# tools/run_app_host_api_tests.ps1
#
# Entry point for the app_host native API contract tests (plan-app-host-api.md).
# M0: legacy baseline (package.json main + preload + contextBridge), old
#     file-manager regression and optional Argus launch smoke.
# M0.5: engine gate fixtures (per-view injection, source identity, navigation
#     policy, async popup decision, no-main probe) are added below as they land.
#
# Usage:
#   pwsh -File tools/run_app_host_api_tests.ps1
#   pwsh -File tools/run_app_host_api_tests.ps1 -SkipFileManager -SkipArgus
#   pwsh -File tools/run_app_host_api_tests.ps1 -BuildDir build-zig-native

param(
    [string]$BuildDir = 'build-zig-native',
    [switch]$SkipLegacy,
    [switch]$SkipFileManager,
    [switch]$SkipArgus,
    [switch]$SkipEngineGate,
    [switch]$EngineGateOnly,
    [string]$ArgusPath = 'H:\迅雷下载\山寨版Argus-win32-x64 (1)\resources\app'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root "$BuildDir\agave_app.exe"
$icacls = Join-Path $env:SystemRoot 'System32\icacls.exe'
$script:failed = 0
$script:passed = 0

if (-not (Test-Path -LiteralPath $exe)) { throw "agave_app.exe not found: $exe" }

function Write-Pass([string]$name, [string]$detail = '') {
    $script:passed++
    $suffix = if ($detail) { " ($detail)" } else { '' }
    Write-Host ("[PASS] $name$suffix") -ForegroundColor Green
}
function Write-Fail([string]$name, [string]$detail = '') {
    $script:failed++
    $suffix = if ($detail) { " ($detail)" } else { '' }
    Write-Host ("[FAIL] $name$suffix") -ForegroundColor Red
}

function Test-ExeLowIntegrity {
    try {
        $aclText = (& $icacls $exe 2>$null) -join "`n"
        return ($aclText -match 'Low Mandatory Level')
    } catch { return $false }
}
$script:lowIntegrity = Test-ExeLowIntegrity

function New-RunDir([string]$tag) {
    $dir = Join-Path $env:TEMP ("agave-app-host-api-" + $tag + "-" + $PID + "-" + (Get-Random))
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    if ($script:lowIntegrity) {
        & $icacls $dir /setintegritylevel '(OI)(CI)Low' | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "icacls failed to label $dir" }
    }
    return $dir
}

function Wait-ProcessExit($proc, [int]$timeoutSec) {
    $deadline = (Get-Date).AddSeconds($timeoutSec)
    while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
        Start-Sleep -Milliseconds 100
    }
    return $proc.HasExited
}

function Stop-TestProcess($proc) {
    if ($proc -and -not $proc.HasExited) {
        try { $proc.Kill() } catch {}
        try { [void]$proc.WaitForExit(2000) } catch {}
    }
}

# ---------------------------------------------------------------------------
# M0: legacy fixture (old Electron-style package.json + preload + contextBridge)
# ---------------------------------------------------------------------------
function Invoke-LegacyMinTest {
    $appDir = Join-Path $root 'examples\app_host\tests\legacy-min'
    $runDir = New-RunDir 'legacy-min'
    $report = Join-Path $runDir 'report.json'
    $stdout = Join-Path $runDir 'out.txt'
    $stderr = Join-Path $runDir 'err.txt'
    $userdata = Join-Path $runDir 'userdata'
    New-Item -ItemType Directory -Path $userdata -Force | Out-Null
    if ($script:lowIntegrity) { & $icacls $userdata /setintegritylevel '(OI)(CI)Low' | Out-Null }

    $saved = @{}
    foreach ($n in @('AGAVE_LEGACY_REPORT', 'AGB_USERDATA')) {
        $saved[$n] = [Environment]::GetEnvironmentVariable($n, 'Process')
    }
    $proc = $null
    try {
        $env:AGAVE_LEGACY_REPORT = $report
        $env:AGB_USERDATA = $userdata
        $argStr = '"{0}"' -f $appDir
        $proc = Start-Process -FilePath $exe -ArgumentList $argStr -WorkingDirectory $root `
            -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $deadline = (Get-Date).AddSeconds(20)
        while ((Get-Date) -lt $deadline -and -not (Test-Path -LiteralPath $report) -and -not $proc.HasExited) {
            Start-Sleep -Milliseconds 150
        }
        if (-not (Test-Path -LiteralPath $report)) {
            Write-Fail 'legacy-min report' "report not produced (exited=$($proc.HasExited))"
            foreach ($f in @($stderr, (Join-Path $root "$BuildDir\agave_app.log"), (Join-Path $env:TEMP 'agave_app.log'))) {
                if (Test-Path -LiteralPath $f) {
                    $tail = Get-Content -LiteralPath $f -Tail 12 -ErrorAction SilentlyContinue
                    if ($tail) { $tail | ForEach-Object { Write-Host "      $_" } }
                }
            }
            return
        }
        $data = Get-Content -LiteralPath $report -Raw -Encoding utf8 | ConvertFrom-Json
        if ($data.ok -eq $true -and $data.bridge -eq 'function') {
            Write-Pass 'legacy-min preload/contextBridge baseline'
        } else {
            Write-Fail 'legacy-min report content' (Get-Content -LiteralPath $report -Raw -Encoding utf8)
        }
        $exited = Wait-ProcessExit $proc 8
        if (-not $exited) { Write-Fail 'legacy-min window closes app'; Stop-TestProcess $proc }
        else { Write-Pass 'legacy-min exits after last window closed' }
    } finally {
        Stop-TestProcess $proc
        foreach ($n in $saved.Keys) {
            if ($null -eq $saved[$n]) { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }
            else { Set-Item "Env:$n" $saved[$n] }
        }
    }
}

# ---------------------------------------------------------------------------
# M0: old file-manager regression (existing standalone test script)
# ---------------------------------------------------------------------------
function Invoke-FileManagerRegression {
    $script = Join-Path $root 'tools\run_file_manager_example_test.ps1'
    if (-not (Test-Path -LiteralPath $script)) { Write-Fail 'file-manager regression' 'script missing'; return }
    $output = & pwsh -NoProfile -File $script -BuildDir $BuildDir 2>&1
    $code = $LASTEXITCODE
    if ($code -eq 0) { Write-Pass 'file-manager legacy regression' }
    else {
        Write-Fail 'file-manager legacy regression' "exit=$code"
        $output | Select-Object -Last 20 | ForEach-Object { Write-Host "      $_" }
    }
}

# ---------------------------------------------------------------------------
# M0: Argus launch smoke (optional; read-only source, killed after settling)
# ---------------------------------------------------------------------------
function Invoke-ArgusSmoke {
    if (-not (Test-Path -LiteralPath $ArgusPath)) {
        Write-Host "[SKIP] Argus smoke: source not found: $ArgusPath" -ForegroundColor Yellow
        return
    }
    $runDir = New-RunDir 'argus'
    $stdout = Join-Path $runDir 'out.txt'
    $stderr = Join-Path $runDir 'err.txt'
    $userdata = Join-Path $runDir 'userdata'
    New-Item -ItemType Directory -Path $userdata -Force | Out-Null
    if ($script:lowIntegrity) { & $icacls $userdata /setintegritylevel '(OI)(CI)Low' | Out-Null }
    $saved = $env:AGB_USERDATA
    $proc = $null
    try {
        $env:AGB_USERDATA = $userdata
        $proc = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $ArgusPath) -WorkingDirectory $root `
            -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        Start-Sleep -Seconds 8
        if ($proc.HasExited) {
            Write-Fail 'Argus launch smoke' "exited early code=$($proc.ExitCode)"
        } else {
            Write-Pass 'Argus launch smoke' 'window loop alive after 8s'
        }
    } finally {
        Stop-TestProcess $proc
        if ($null -eq $saved) { Remove-Item Env:AGB_USERDATA -ErrorAction SilentlyContinue }
        else { $env:AGB_USERDATA = $saved }
    }
}

# ---------------------------------------------------------------------------
# M0.5: engine hard gate (per-view injection, realm isolation, navigation
# policy/redirect rejection, async popup decision, message source identity)
# ---------------------------------------------------------------------------
function Invoke-EngineGate {
    $probe = Join-Path $root "$BuildDir\agave_engine_gate_probe.exe"
    $server = Join-Path $root 'examples\app_host\tests\engine_gate_server.py'
    $www = Join-Path $root 'examples\app_host\tests\engine_gate\www'
    if (-not (Test-Path -LiteralPath $probe)) {
        Write-Fail 'engine gate probe' "missing $probe (run tools/build_project.ps1 first)"
        return
    }
    $python = (Get-Command python -ErrorAction SilentlyContinue | Select-Object -First 1).Source
    if (-not $python) { Write-Fail 'engine gate server' 'python not found on PATH'; return }

    $runDir = New-RunDir 'engine-gate'
    $out = Join-Path $runDir 'probe-out.txt'
    $err = Join-Path $runDir 'probe-err.txt'
    $reqLog = Join-Path $runDir 'requests.log'
    $srvOut = Join-Path $runDir 'server-out.txt'
    $srvErr = Join-Path $runDir 'server-err.txt'

    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = ([System.Net.IPEndPoint]$listener.LocalEndpoint).Port
    $listener.Stop()
    $base = "http://127.0.0.1:$port"

    $srv = $null
    $proc = $null
    try {
        $srv = Start-Process -FilePath $python -ArgumentList @(
            "`"$server`"", '--port', $port, '--root', "`"$www`"", '--log', "`"$reqLog`""
        ) -PassThru -WindowStyle Hidden -RedirectStandardOutput $srvOut -RedirectStandardError $srvErr

        $ready = $false
        $deadline = (Get-Date).AddSeconds(5)
        while ((Get-Date) -lt $deadline) {
            if ($srv.HasExited) { break }
            $client = [System.Net.Sockets.TcpClient]::new()
            try {
                $ar = $client.BeginConnect('127.0.0.1', $port, $null, $null)
                if ($ar.AsyncWaitHandle.WaitOne(150) -and $client.Connected) { $ready = $true }
            } catch {} finally { $client.Close() }
            if ($ready) { break }
            Start-Sleep -Milliseconds 80
        }
        if (-not $ready) {
            Write-Fail 'engine gate server' "fixture server did not listen on $port"
            if (Test-Path -LiteralPath $srvErr) { Get-Content -LiteralPath $srvErr -Tail 8 | ForEach-Object { Write-Host "      $_" } }
            return
        }

        $proc = Start-Process -FilePath $probe -ArgumentList @('--base', $base) -WorkingDirectory $root `
            -PassThru -RedirectStandardOutput $out -RedirectStandardError $err
        if (-not (Wait-ProcessExit $proc 30)) {
            Write-Fail 'engine gate probe' 'timed out after 30s'
            return
        }
        $code = $proc.ExitCode
        $text = if (Test-Path -LiteralPath $out) { Get-Content -LiteralPath $out -Raw -Encoding utf8 } else { '' }
        if (Test-Path -LiteralPath $err) {
            $errText = Get-Content -LiteralPath $err -Raw -Encoding utf8
            if ($errText) { $text = $text + "`n" + $errText }
        }
        $lines = @($text -split "`r?`n")

        function Test-Line([string]$needle) {
            return ($lines | Where-Object { $_.Trim() -eq $needle }).Count -gt 0
        }
        function Test-Any([string]$pattern) {
            return ($lines | Where-Object { $_ -match $pattern }).Count -gt 0
        }

        if ($code -eq 0 -and (Test-Line 'GATE-RESULT failures=0')) {
            Write-Pass 'engine gate probe exit' "failures=0"
        } else {
            Write-Fail 'engine gate probe exit' "exit=$code"
            $lines | Select-Object -Last 20 | ForEach-Object { Write-Host "      $_" }
        }

        if ((Test-Any '^summary_a=1$') -and (Test-Any '^summary_b=1$') -and
            (Test-Any '^summary_bad=0$') -and
            (Test-Any '^page2_ok=1 url_has_page2=1$')) {
            Write-Pass 'engine gate per-view injection / iframe isolation'
        } else {
            Write-Fail 'engine gate per-view injection / iframe isolation'
        }

        if ((Test-Any '^popup_cb=1 .*thread_diff=1$') -and
            (Test-Any '^popup_ticks_before=\d+ popup_ticks_after=\d+ ticked=1$') -and
            (Test-Any '^popup_tag_ok=1 popup_bad=0$')) {
            Write-Pass 'engine gate async popup decision / popup has no host'
        } else {
            Write-Fail 'engine gate async popup decision / popup has no host'
        }

        if ((Test-Any '^blocked_rejected=1 outside_loaded=0 url_has_blocked=0$') -and
            (Test-Any '^redirect_rejected=1 redirect_target_loaded=0 url_has_target=0$')) {
            Write-Pass 'engine gate navigation/redirect policy'
        } else {
            Write-Fail 'engine gate navigation/redirect policy'
        }

        if (Test-Path -LiteralPath $reqLog) {
            $requests = @(Get-Content -LiteralPath $reqLog -Encoding utf8)
            $required = @('/allowed/index.html', '/allowed/frame.html', '/allowed/worker.js',
                          '/allowed/popup.html', '/allowed/page2.html', '/allowed/redirect')
            $missing = @($required | Where-Object { $requests -notcontains $_ })
            $leaked = @($requests | Where-Object { $_ -match '^/outside/' })
            if ($missing.Count -eq 0 -and $leaked.Count -eq 0) {
                Write-Pass 'engine gate rejected targets never hit network'
            } else {
                Write-Fail 'engine gate rejected targets never hit network' ("missing={0} leaked={1}" -f ($missing -join ','), ($leaked -join ','))
            }
        } else {
            Write-Fail 'engine gate rejected targets never hit network' 'request log missing'
        }
    } finally {
        Stop-TestProcess $proc
        Stop-TestProcess $srv
    }
}

Write-Host "app_host API tests (exe=$exe, M0 legacy baseline + engine gate)"
if ($EngineGateOnly) {
    Invoke-EngineGate
} else {
    if (-not $SkipLegacy) { Invoke-LegacyMinTest }
    if (-not $SkipEngineGate) { Invoke-EngineGate }
    if ($true) {
        if (-not $SkipFileManager) { Invoke-FileManagerRegression }
        if (-not $SkipArgus) { Invoke-ArgusSmoke }
    }
}

Write-Host ("app_host API tests: {0} passed, {1} failed" -f $script:passed, $script:failed)
if ($script:failed -gt 0) { exit 1 }
Write-Host 'app_host API checks passed' -ForegroundColor Green