# tools/run_app_host_api_tests.ps1
#
# Entry point for the app_host native API contract tests (plan-app-host-api.md).
# M0: legacy baseline (package.json main + preload + contextBridge), old
#     file-manager regression and optional Argus launch smoke.
# M0.5: engine gate fixtures (per-view injection, source identity, navigation
#     policy, async popup decision, no-main probe) are added below as they land.
# M1: native manifest discovery/validation, no-main window startup, App Realm
#     global host, broker capability enforcement, window.open/shell allowlist,
#     cancellation and tick progress, invalid manifest error exit.
# M2: host.app args, host.window.current state/controls/events/fullscreen,
#     host.paths per-app dirs, closing interception/async confirmation,
#     child capability subset.
#
# Usage:
#   pwsh -File tools/run_app_host_api_tests.ps1
#   pwsh -File tools/run_app_host_api_tests.ps1 -SkipFileManager -SkipArgus
#   pwsh -File tools/run_app_host_api_tests.ps1 -BuildDir build-zig-native

param(
    [string]$BuildDir = 'build-zig-native',
    [switch]$SkipLegacy,
    [switch]$SkipNative,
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

# ---------------------------------------------------------------------------
# M1: native app_host API fixtures
# ---------------------------------------------------------------------------
function Read-JsonLines([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return @() }
    $items = @()
    foreach ($line in @(Get-Content -LiteralPath $path -Encoding utf8)) {
        $t = $line.Trim()
        if (-not $t) { continue }
        try { $items += ($t | ConvertFrom-Json) } catch {}
    }
    return $items
}

function Set-TestEnv([hashtable]$values, [hashtable]$saved) {
    foreach ($n in $values.Keys) {
        $saved[$n] = [Environment]::GetEnvironmentVariable($n, 'Process')
        $v = $values[$n]
        if ($null -eq $v) { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }
        else { Set-Item "Env:$n" $v }
    }
}

function Restore-TestEnv([hashtable]$saved) {
    foreach ($n in $saved.Keys) {
        if ($null -eq $saved[$n]) { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }
        else { Set-Item "Env:$n" $saved[$n] }
    }
}

function Invoke-NativeMinTest {
    $appDir = Join-Path $root 'examples\app_host\tests\native-min'
    $runDir = New-RunDir 'native-min'
    $report = Join-Path $runDir 'report.jsonl'
    $stdout = Join-Path $runDir 'out.txt'
    $stderr = Join-Path $runDir 'err.txt'
    $saved = @{}
    $proc = $null
    try {
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_HOST_TEST_REPORT = $report
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = (Join-Path $runDir 'paths')
        } $saved
        $proc = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $appDir) -WorkingDirectory $root `
            -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $deadline = (Get-Date).AddSeconds(20)
        while ((Get-Date) -lt $deadline -and -not (Test-Path -LiteralPath $report) -and -not $proc.HasExited) {
            Start-Sleep -Milliseconds 120
        }
        $lines = @(Read-JsonLines $report)
        $r = $lines | Where-Object { $_.tag -eq 'native-min' } | Select-Object -First 1
        if (-not $r) {
            Write-Fail 'native-min report' "missing report (exited=$($proc.HasExited))"
            return
        }
        $d = $r.data
        $ok = ($d.host -eq $true) -and ($d.realm -eq 'view') -and
              ($d.info.id -eq 'native-min') -and ($d.info.name -eq 'Native Min') -and
              ($d.info.version -eq '1.2.3') -and ($d.info.apiVersion -eq 1) -and
              ($d.undeclaredLocal -eq 'E_CAPABILITY') -and ($d.undeclaredRaw -eq 'E_CAPABILITY') -and
              ($d.shellLocal -eq 'E_CAPABILITY') -and ($d.shellRaw -eq 'E_CAPABILITY') -and
              ($d.shellBadScheme -eq 'E_CAPABILITY') -and
              ($d.traversal -eq 'E_CAPABILITY') -and ($d.missingEntry -eq 'E_BAD_ARG') -and
              ($d.cancel -eq 'E_CANCELLED') -and
              ($d.ticksAtCancel -gt $d.ticksBeforeAbort) -and
              ($d.ticksAfterCancel -gt $d.ticksAtCancel)
        if ($ok) { Write-Pass 'native-min view host/broker/capability/cancel/tick' }
        else { Write-Fail 'native-min report values' ($r | ConvertTo-Json -Depth 6 -Compress) }

        $errText = if (Test-Path -LiteralPath $stderr) { Get-Content -LiteralPath $stderr -Raw -Encoding utf8 } else { '' }
        if ($errText -notmatch '\[nav\] rejected by host') {
            Write-Pass 'native-min navigation stays inside app root'
        } else {
            Write-Fail 'native-min navigation stays inside app root' 'host rejected an inside-root load'
        }

        $exited = Wait-ProcessExit $proc 8
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-min no-main closes after last window (exit 0)' }
        else { Write-Fail 'native-min no-main exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeMainMinTest {
    $appDir = Join-Path $root 'examples\app_host\tests\native-main-min'
    $runDir = New-RunDir 'native-main-min'
    $report = Join-Path $runDir 'report.jsonl'
    $stdout = Join-Path $runDir 'out.txt'
    $stderr = Join-Path $runDir 'err.txt'
    $saved = @{}
    $proc = $null
    try {
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_HOST_TEST_REPORT = $report
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = (Join-Path $runDir 'paths')
        } $saved
        $proc = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $appDir) -WorkingDirectory $root `
            -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $deadline = (Get-Date).AddSeconds(20)
        while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
            $cur = @(Read-JsonLines $report)
            if (($cur | Where-Object { $_.tag -eq 'native-main' }).Count -gt 0 -and
                ($cur | Where-Object { $_.tag -eq 'native-main-child' }).Count -gt 0) { break }
            Start-Sleep -Milliseconds 120
        }
        $lines = @(Read-JsonLines $report)
        $main = $lines | Where-Object { $_.tag -eq 'native-main' } | Select-Object -First 1
        $child = $lines | Where-Object { $_.tag -eq 'native-main-child' } | Select-Object -First 1
        if (-not $main -or -not $child) {
            Write-Fail 'native-main-min reports' ("main={0} child={1}" -f [bool]$main, [bool]$child)
            return
        }
        $dm = $main.data
        $okMain = ($dm.host -eq $true) -and ($dm.realm -eq 'app') -and
                  ($dm.info.id -eq 'native-main-min') -and ($dm.info.version -eq '2.0.0') -and
                  ($dm.info.apiVersion -eq 1) -and
                  ($dm.traversal -eq 'E_CAPABILITY') -and ($dm.missing -eq 'E_BAD_ARG') -and
                  ($dm.opened.windowId -gt 0)
        if ($okMain) { Write-Pass 'native-main-min App Realm host + window.open policy' }
        else { Write-Fail 'native-main-min main report values' ($main | ConvertTo-Json -Depth 6 -Compress) }

        $dc = $child.data
        $okChild = ($dc.host -eq $true) -and ($dc.realm -eq 'view') -and
                   ($dc.info.id -eq 'native-main-min') -and ($dc.undeclared -eq 'E_CAPABILITY')
        if ($okChild) { Write-Pass 'native-main-min child view host + capability' }
        else { Write-Fail 'native-main-min child report values' ($child | ConvertTo-Json -Depth 6 -Compress) }

        $exited = Wait-ProcessExit $proc 8
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-main-min closes after child window (exit 0)' }
        else { Write-Fail 'native-main-min exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-BadManifestTest {
    $appDir = Join-Path $root 'examples\app_host\tests\bad-manifest'
    $runDir = New-RunDir 'bad-manifest'
    $stdout = Join-Path $runDir 'out.txt'
    $stderr = Join-Path $runDir 'err.txt'
    $saved = @{}
    $proc = $null
    try {
        Set-TestEnv @{ AGAVE_APP_NO_DIALOG = '1'; AGAVE_HOST_TEST_API = $null; AGAVE_HOST_TEST_REPORT = $null; AGAVE_HOST_PATHS_ROOT = $null } $saved
        $proc = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $appDir) -WorkingDirectory $root `
            -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $exited = Wait-ProcessExit $proc 8
        $errText = if (Test-Path -LiteralPath $stderr) { Get-Content -LiteralPath $stderr -Raw -Encoding utf8 } else { '' }
        if ($exited -and $proc.ExitCode -ne 0 -and
            $errText -match 'Invalid app manifest' -and $errText -match 'id must not contain path separators') {
            Write-Pass 'invalid manifest exits non-zero with explicit error'
        } else {
            Write-Fail 'invalid manifest rejection' ("exited={0} code={1} err={2}" -f $exited, $proc.ExitCode, ($errText -replace "`r?`n", ' | '))
            Stop-TestProcess $proc
        }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

# ---------------------------------------------------------------------------
# M2: host.app args, host.window.current controls/events/fullscreen,
#     host.paths isolation, closing interception + async delay, child subset
# ---------------------------------------------------------------------------
function Test-SamePath([string]$actual, [string]$expected) {
    if (-not $actual -or -not $expected) { return $false }
    return ($actual.TrimEnd('\') -ieq $expected.TrimEnd('\'))
}

function Invoke-NativeM2Test {
    $appDir = Join-Path $root 'examples\app_host\tests\native-m2'
    $runDir = New-RunDir 'native-m2'
    $pathsRoot = Join-Path $runDir 'paths'
    $report = Join-Path $runDir 'report.jsonl'
    $stdout = Join-Path $runDir 'out.txt'
    $stderr = Join-Path $runDir 'err.txt'
    $saved = @{}
    $proc = $null
    try {
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_HOST_TEST_REPORT = $report
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $proc = Start-Process -FilePath $exe -ArgumentList @(('"{0}"' -f $appDir), '--m2-echo') `
            -WorkingDirectory $root -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $deadline = (Get-Date).AddSeconds(25)
        while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
            if ((Test-Path -LiteralPath $report) -and @(Read-JsonLines $report).Count -gt 0) { Start-Sleep -Milliseconds 300; break }
            Start-Sleep -Milliseconds 150
        }
        $r = @(Read-JsonLines $report) | Where-Object { $_.tag -eq 'native-m2' } | Select-Object -First 1
        if (-not $r) {
            Write-Fail 'native-m2 report' "missing report (exited=$($proc.HasExited))"
            return
        }
        $d = $r.data
        $events = @($d.events | ForEach-Object { $_.name })

        $okIdentity = ($d.host -eq $true) -and ($d.realm -eq 'view') -and
            ($d.hasCurrent -eq $true) -and ($d.currentId -eq 1) -and
            ($d.initialTitle -eq 'M2 Main') -and ($d.hasState -eq $true) -and
            (@($d.args) -contains '--m2-echo') -and
            ($d.info.id -eq 'native-m2') -and
            ($d.state0.id -eq 1) -and ($d.state0.closed -eq $false) -and ($d.state0.visible -eq $true)
        if ($okIdentity) { Write-Pass 'native-m2 window.current identity/state/args' }
        else { Write-Fail 'native-m2 identity/state/args' ($r | ConvertTo-Json -Depth 6 -Compress) }

        $needEvents = @('title', 'maximize', 'unmaximize', 'minimize', 'restore',
                        'enter-fullscreen', 'leave-fullscreen')
        $missingEvents = @($needEvents | Where-Object { $events -notcontains $_ })
        $okControls = ($d.afterTitle.title -eq 'M2 Renamed') -and
            ($d.afterTitle.currentTitle -eq 'M2 Renamed') -and
            ($d.afterMax.maximized -eq $true) -and ($d.afterRestoreMax.maximized -eq $false) -and
            ($d.afterMin.minimized -eq $true) -and ($d.afterRestoreMin.minimized -eq $false) -and
            ($d.afterFullscreen.fullscreen -eq $true) -and
            ($d.afterLeaveFullscreen.fullscreen -eq $false) -and
            ($d.focusedState.focused -eq $true) -and ($missingEvents.Count -eq 0)
        if ($okControls) { Write-Pass 'native-m2 title/maximize/minimize/fullscreen/focus + events' }
        else { Write-Fail 'native-m2 window controls/events' ("missingEvents={0} data={1}" -f ($missingEvents -join ','), ($r | ConvertTo-Json -Depth 6 -Compress)) }

        $expectedApp = Join-Path $pathsRoot 'native-m2'
        $subNames = @('data', 'cache', 'logs', 'temp', 'resources')
        $pathsOk = $true
        $pathDetail = @()
        foreach ($n in $subNames) {
            $actual = $d.paths.$n
            $expected = Join-Path $expectedApp $n
            if (-not (Test-SamePath $actual $expected) -or -not (Test-Path -LiteralPath $expected -PathType Container)) {
                $pathsOk = $false; $pathDetail += "$n=$actual"
            }
        }
        $logOk = Test-Path -LiteralPath (Join-Path $expectedApp 'logs\host.log')
        $distinct = (@($subNames | ForEach-Object { $d.paths.$_ } | Select-Object -Unique).Count -eq 5)
        if ($pathsOk -and $logOk -and $distinct) { Write-Pass 'native-m2 host.paths isolated per-app dirs + app log' }
        else { Write-Fail 'native-m2 host.paths' ("detail={0} log={1} distinct={2}" -f ($pathDetail -join ';'), $logOk, $distinct) }

        if ($d.secretsRaw -eq 'E_CAPABILITY') { Write-Pass 'native-m2 undeclared service rejected by host' }
        else { Write-Fail 'native-m2 undeclared service' "secretsRaw=$($d.secretsRaw)" }

        $exited = Wait-ProcessExit $proc 8
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m2 window.close exits cleanly' }
        else { Write-Fail 'native-m2 exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeMainM2Test {
    $appDir = Join-Path $root 'examples\app_host\tests\native-main-m2'
    $runDir = New-RunDir 'native-main-m2'
    $pathsRoot = Join-Path $runDir 'paths'
    $report = Join-Path $runDir 'report.jsonl'
    $stdout = Join-Path $runDir 'out.txt'
    $stderr = Join-Path $runDir 'err.txt'
    $saved = @{}
    $proc = $null
    try {
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_HOST_TEST_REPORT = $report
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $proc = Start-Process -FilePath $exe -ArgumentList @(('"{0}"' -f $appDir), '--m2-main-arg') `
            -WorkingDirectory $root -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $deadline = (Get-Date).AddSeconds(25)
        while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
            $cur = @(Read-JsonLines $report)
            if (($cur | Where-Object { $_.tag -eq 'native-main-m2' }).Count -gt 0 -and
                ($cur | Where-Object { $_.tag -eq 'main-child-closed' }).Count -gt 0) { break }
            Start-Sleep -Milliseconds 150
        }
        $lines = @(Read-JsonLines $report)
        function Pick([string]$tag) { return ($lines | Where-Object { $_.tag -eq $tag } | Select-Object -First 1) }
        $main = Pick 'native-main-m2'
        $checks = Pick 'child-checks'
        $blocked = Pick 'child-blocked'
        $allow = Pick 'child-allow'
        $closed = Pick 'main-child-closed'
        if (-not ($main -and $checks -and $blocked -and $allow -and $closed)) {
            Write-Fail 'native-main-m2 reports' ("main={0} checks={1} blocked={2} allow={3} closed={4}" -f [bool]$main, [bool]$checks, [bool]$blocked, [bool]$allow, [bool]$closed)
            return
        }
        $expectedData = Join-Path (Join-Path $pathsRoot 'native-main-m2') 'data'
        $dm = $main.data
        $okMain = ($dm.host -eq $true) -and ($dm.realm -eq 'app') -and ($dm.currentIsNull -eq $true) -and
            (@($dm.args) -contains '--m2-main-arg') -and ($dm.info.id -eq 'native-main-m2') -and
            (Test-SamePath $dm.paths $expectedData) -and ($dm.secretsRaw -eq 'E_CAPABILITY') -and
            ($dm.opened.windowId -gt 0)
        if ($okMain) { Write-Pass 'native-main-m2 App Realm args/paths/open child' }
        else { Write-Fail 'native-main-m2 main report' ($main | ConvertTo-Json -Depth 6 -Compress) }

        $dc = $checks.data
        $okChild = ($dc.host -eq $true) -and ($dc.realm -eq 'view') -and
            ($dc.currentId -eq $dm.opened.windowId) -and ($dc.state.id -eq $dc.currentId) -and
            ($dc.state.title -eq 'Child') -and ($dc.afterTitle.title -eq 'Child Renamed') -and
            ($dc.afterTitle.currentTitle -eq 'Child Renamed') -and
            ($dc.openLocal -eq 'E_CAPABILITY') -and ($dc.openRaw -eq 'E_CAPABILITY') -and
            ($dc.pathsLocal -eq 'E_CAPABILITY') -and ($dc.pathsRaw -eq 'E_CAPABILITY') -and
            (Test-SamePath $dc.dataPath $expectedData)
        if ($okChild) { Write-Pass 'native-main-m2 child capability subset enforced (local + host)' }
        else { Write-Fail 'native-main-m2 child checks' ($checks | ConvertTo-Json -Depth 6 -Compress) }

        $db = $blocked.data
        $okBlocked = ($db.alive -eq $true) -and ($db.closingCount -eq 1) -and ($db.stateClosed -eq $false)
        if ($okBlocked) { Write-Pass 'native-main-m2 closing listener blocks close' }
        else { Write-Fail 'native-main-m2 close block' ($blocked | ConvertTo-Json -Depth 6 -Compress) }

        $da = $allow.data
        $dx = $closed.data
        $delta = [double]$dx.at - [double]$da.at
        $okAsync = ($dx.windowId -eq $dc.currentId) -and ($delta -ge 200)
        if ($okAsync) { Write-Pass 'native-main-m2 async closing delay honored + closed event' "deltaMs=$([int]$delta)" }
        else { Write-Fail 'native-main-m2 async closing' ("delta={0} closedWindow={1} childWindow={2}" -f $delta, $dx.windowId, $dc.currentId) }

        $logOk = Test-Path -LiteralPath (Join-Path (Join-Path $pathsRoot 'native-main-m2') 'logs\host.log')
        if ($logOk) { Write-Pass 'native-main-m2 app-private host log' } else { Write-Fail 'native-main-m2 app-private host log' 'missing logs\host.log' }

        $exited = Wait-ProcessExit $proc 8
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-main-m2 exits cleanly after child closes' }
        else { Write-Fail 'native-main-m2 exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

Write-Host "app_host API tests (exe=$exe, M0 legacy + engine gate + M1/M2 native API)"
if ($EngineGateOnly) {
    Invoke-EngineGate
} else {
    if (-not $SkipLegacy) { Invoke-LegacyMinTest }
    if (-not $SkipEngineGate) { Invoke-EngineGate }
    if (-not $SkipNative) {
        Invoke-NativeMinTest
        Invoke-NativeMainMinTest
        Invoke-BadManifestTest
        Invoke-NativeM2Test
        Invoke-NativeMainM2Test
    }
    if ($true) {
        if (-not $SkipFileManager) { Invoke-FileManagerRegression }
        if (-not $SkipArgus) { Invoke-ArgusSmoke }
    }
}

Write-Host ("app_host API tests: {0} passed, {1} failed" -f $script:passed, $script:failed)
if ($script:failed -gt 0) { exit 1 }
Write-Host 'app_host API checks passed' -ForegroundColor Green