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
# M3: host.secrets (DPAPI per-app key + AES-256-GCM store, fail-closed).
# M4: host.dialog (openFile/openFolder/saveFile, cancel/E_BUSY) + host.fs
#     handles (file/dir methods, sandboxed relative paths, reparse checks,
#     watch, AbortSignal cancellation, lifetime/ownership errors).
# M5: host.services provide/call/events/abort/timeout/dispose.
# M6a: quit state machine, before-quit preventDefault/wait/timeout,
#     singleInstance + WM_QUERYENDSESSION.
# M6b: host.native whitelist load, host.tasks quit coordination/timeout,
#     host.log rotation/levels and capability denials.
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

function Invoke-HostBinaryContractTest {
    $bytes = [IO.File]::ReadAllBytes($exe)
    if ($bytes.Length -lt 0x100) { Write-Fail 'host binary is a Windows GUI app' 'exe too small'; return }
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    $subsystem = [BitConverter]::ToUInt16($bytes, $pe + 24 + 68)
    if ($subsystem -eq 2) {
        Write-Pass 'host binary is a Windows GUI app' "PE subsystem=$subsystem"
    } else {
        Write-Fail 'host binary is a Windows GUI app' "PE subsystem=$subsystem (expected 2/GUI)"
    }
}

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
    $a = $actual.Replace('/', '\').TrimEnd('\')
    $b = $expected.Replace('/', '\').TrimEnd('\')
    return ($a -ieq $b)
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

function Start-NativeFixtureProcess([string]$appDir, [string]$reportPath, [string]$outPath, [string]$errPath, [string[]]$ExtraArgs = @()) {
    Set-Item Env:AGAVE_HOST_TEST_REPORT $reportPath
    $argList = @(('"{0}"' -f $appDir)) + $ExtraArgs
    $p = Start-Process -FilePath $exe -ArgumentList $argList `
        -WorkingDirectory $root -PassThru -RedirectStandardOutput $outPath -RedirectStandardError $errPath
    $deadline = (Get-Date).AddSeconds(25)
    while ((Get-Date) -lt $deadline -and -not $p.HasExited) {
        if ((Test-Path -LiteralPath $reportPath) -and @(Read-JsonLines $reportPath).Count -gt 0) {
            Start-Sleep -Milliseconds 300
            break
        }
        Start-Sleep -Milliseconds 120
    }
    return $p
}

# ---------------------------------------------------------------------------
# M3: host.secrets (DPAPI-wrapped per-app key + AES-256-GCM store)
# ---------------------------------------------------------------------------
function Invoke-NativeSecretsTest {
    $mainDir = Join-Path $root 'examples\app_host\tests\native-secrets'
    $readDir = Join-Path $root 'examples\app_host\tests\native-secrets-read'
    $tamperDir = Join-Path $root 'examples\app_host\tests\native-secrets-fail'
    $keyfailDir = Join-Path $root 'examples\app_host\tests\native-secrets-keyfail'
    $runDir = New-RunDir 'native-secrets'
    $pathsRoot = Join-Path $runDir 'paths'
    $saved = @{}
    $proc = $null
    try {
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved

        # 1) normal CRUD / concurrency / clear / persistence value
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $mainDir $report (Join-Path $runDir 'out1.txt') (Join-Path $runDir 'err1.txt')
        $r = @(Read-JsonLines $report) | Where-Object { $_.tag -eq 'native-secrets' } | Select-Object -First 1
        if (-not $r) {
            Write-Fail 'native-secrets report' "missing report (exited=$($proc.HasExited))"
        } else {
            $d = $r.data
            $errs = @($d.errors)
            $okApi = ($d.host -eq $true) -and ($d.realm -eq 'view') -and ($d.hasSecretsApi -eq $true)
            if ($okApi) { Write-Pass 'native-secrets global host.secrets API in View' }
            else { Write-Fail 'native-secrets host surface' ($r | ConvertTo-Json -Depth 6 -Compress) }

            $okBasic = ($null -eq $d.getMissing) -and ($d.hasMissing -eq $false) -and
                ($d.set1 -eq $true) -and ($d.get1 -eq 'secret-value-7f3a9c') -and ($d.has1 -eq $true)
            if ($okBasic) { Write-Pass 'native-secrets get missing null / set / get roundtrip / has' }
            else { Write-Fail 'native-secrets basic roundtrip' ($r | ConvertTo-Json -Depth 6 -Compress) }

            $okConc = ($d.concurrentSets -eq 10) -and ($d.concurrentOk -eq $true) -and ($errs.Count -eq 0)
            if ($okConc) { Write-Pass 'native-secrets concurrent set/get 10 keys complete and intact' }
            else { Write-Fail 'native-secrets concurrency' ("sets={0} ok={1} errors={2}" -f $d.concurrentSets, $d.concurrentOk, ($errs -join ',')) }

            $okDel = ($d.delete1 -eq $true) -and ($d.deleteAgain -eq $false) -and
                ($d.hasDeleted -eq $false) -and ($null -eq $d.getDeleted) -and
                ($d.cleared -eq $true) -and ($d.hasAfterClear -eq $false) -and ($null -eq $d.getAfterClear)
            if ($okDel) { Write-Pass 'native-secrets delete idempotence / clear' }
            else { Write-Fail 'native-secrets delete/clear' ($r | ConvertTo-Json -Depth 6 -Compress) }

            $okPersist = ($d.finalSet -eq $true) -and ($d.finalGet -eq 'persist-me-4d2e') -and
                ($d.badArgCode -eq 'E_BAD_ARG')
            if ($okPersist) { Write-Pass 'native-secrets persisted value + bad argument rejected' }
            else { Write-Fail 'native-secrets persistence/bad-arg' ($r | ConvertTo-Json -Depth 6 -Compress) }
        }
        $exited1 = Wait-ProcessExit $proc 8
        if ($exited1 -and $proc.ExitCode -eq 0) { Write-Pass 'native-secrets exits cleanly' }
        else { Write-Fail 'native-secrets exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 2) on-disk invariants: ciphertext only, key DPAPI-wrapped, no temp leftovers
        $secDir = Join-Path $pathsRoot 'native-secrets\data\secrets'
        $keyPath = Join-Path $secDir 'key.dat'
        $storePath = Join-Path $secDir 'secrets.v1.json'
        $keyBytes = if (Test-Path -LiteralPath $keyPath) { [IO.File]::ReadAllBytes($keyPath) } else { @() }
        $storeText = if (Test-Path -LiteralPath $storePath) { [IO.File]::ReadAllText($storePath, [Text.Encoding]::UTF8) } else { '' }
        $keyText = [Text.Encoding]::UTF8.GetString([byte[]]$keyBytes)
        $magicOk = ($keyBytes.Length -gt 40) -and ($keyText.StartsWith('AGK1'))
        $storeObj = $null
        try { $storeObj = $storeText | ConvertFrom-Json } catch {}
        $entriesProps = if ($storeObj -and $storeObj.entries) { @($storeObj.entries.PSObject.Properties) } else { @() }
        $persist = if ($storeObj -and $storeObj.entries) { $storeObj.entries.persist } else { $null }
        $entryOk = ($null -ne $persist) -and
            ($persist.nonce -is [string]) -and ($persist.ciphertext -is [string]) -and
            ($persist.nonce.Length -ge 16) -and ($persist.ciphertext.Length -ge 24)
        $versionOk = ($storeObj -and $storeObj.version -eq 1 -and $storeObj.appId -eq 'native-secrets')
        $onlyPersist = ($entriesProps.Count -eq 1) -and ($entriesProps[0].Name -eq 'persist')
        $leaks = @('secret-value-7f3a9c', 'persist-me-4d2e', 'val-0', 'val-9') |
            Where-Object { $keyText.Contains($_) -or $storeText.Contains($_) }
        $tmpLeft = @(Get-ChildItem -LiteralPath $secDir -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -like '*.tmp*' })
        if ($magicOk -and $versionOk -and $entryOk -and $onlyPersist -and ($leaks.Count -eq 0) -and ($tmpLeft.Count -eq 0)) {
            Write-Pass 'native-secrets disk: DPAPI key header, GCM entries, no plaintext, no temp files'
        } else {
            Write-Fail 'native-secrets disk invariants' ("magic={0} version={1} entry={2} onlyPersist={3} leaks={4} tmp={5}" -f $magicOk, $versionOk, $entryOk, $onlyPersist, ($leaks -join ','), ($tmpLeft.Name -join ','))
        }

        # 2b) a second process as the same user reads the persisted value back
        $readReport = Join-Path $runDir 'read.jsonl'
        $proc = Start-NativeFixtureProcess $readDir $readReport (Join-Path $runDir 'out-read.txt') (Join-Path $runDir 'err-read.txt')
        $rr = @(Read-JsonLines $readReport) | Where-Object { $_.tag -eq 'native-secrets-read' } | Select-Object -First 1
        $rd = if ($rr) { $rr.data } else { $null }
        if ($rd -and ($rd.value -eq 'persist-me-4d2e') -and ($null -eq $rd.error)) {
            Write-Pass 'native-secrets same-user new process decrypts persisted value'
        } else {
            Write-Fail 'native-secrets cross-process read' (($rr | ConvertTo-Json -Depth 6 -Compress))
        }
        if (Wait-ProcessExit $proc 8) {} else { Stop-TestProcess $proc }

        # 3) tampered ciphertext must fail closed and leave file intact
        if ($persist -and $persist.ciphertext) {
            $origCt = [string]$persist.ciphertext
            $ctBytes = [Convert]::FromBase64String($origCt)
            $ctBytes[0] = $ctBytes[0] -bxor 0xFF
            $badCt = [Convert]::ToBase64String($ctBytes)
            $corrupt = $storeText.Replace($origCt, $badCt)
            if ($corrupt -ne $storeText) {
                [IO.File]::WriteAllText($storePath, $corrupt, [Text.UTF8Encoding]::new($false))
                $keyBefore = [Convert]::ToBase64String([byte[]]$keyBytes)
                $report2 = Join-Path $runDir 'tamper.jsonl'
                $proc = Start-NativeFixtureProcess $tamperDir $report2 (Join-Path $runDir 'out2.txt') (Join-Path $runDir 'err2.txt')
                $f = @(Read-JsonLines $report2) | Where-Object { $_.tag -eq 'native-secrets-fail' } | Select-Object -First 1
                $fd = if ($f) { $f.data } else { $null }
                $allDecryptFail = $fd -and
                    ($fd.getCode -eq 'E_SECRET_DECRYPT') -and ($fd.setCode -eq 'E_SECRET_DECRYPT') -and
                    ($fd.hasCode -eq 'E_SECRET_DECRYPT') -and ($fd.clearCode -eq 'E_SECRET_DECRYPT') -and
                    ($fd.deleteCode -eq 'E_SECRET_DECRYPT')
                if ($allDecryptFail) { Write-Pass 'native-secrets tampered ciphertext fails closed (get/set/has/clear/delete E_SECRET_DECRYPT)' }
                else { Write-Fail 'native-secrets tampered ciphertext' (($f | ConvertTo-Json -Depth 6 -Compress)) }
                $afterText = [IO.File]::ReadAllText($storePath, [Text.Encoding]::UTF8)
                $afterKey = [Convert]::ToBase64String([IO.File]::ReadAllBytes($keyPath))
                if (($afterText -ceq $corrupt) -and ($afterKey -eq $keyBefore)) {
                    Write-Pass 'native-secrets tampered store/key preserved, not silently cleared'
                } else {
                    Write-Fail 'native-secrets tampered store preserved' ("storeSame={0} keySame={1}" -f ($afterText -ceq $corrupt), ($afterKey -eq $keyBefore))
                }
                if (Wait-ProcessExit $proc 8) {} else { Stop-TestProcess $proc }
            } else {
                Write-Fail 'native-secrets tamper setup' 'ciphertext replacement no-op'
            }
        } else {
            Write-Fail 'native-secrets tamper setup' 'persist entry missing on disk'
        }

        # 4) corrupted key.dat must fail closed for get/set/clear
        $kfSecDir = Join-Path $pathsRoot 'native-secrets-keyfail\data\secrets'
        New-Item -ItemType Directory -Force -Path $kfSecDir | Out-Null
        $kfKey = Join-Path $kfSecDir 'key.dat'
        $garbage = 'not-a-dpapi-key-file'
        [IO.File]::WriteAllText($kfKey, $garbage, [Text.UTF8Encoding]::new($false))
        $report3 = Join-Path $runDir 'keyfail.jsonl'
        $proc = Start-NativeFixtureProcess $keyfailDir $report3 (Join-Path $runDir 'out3.txt') (Join-Path $runDir 'err3.txt')
        $kf = @(Read-JsonLines $report3) | Where-Object { $_.tag -eq 'native-secrets-keyfail' } | Select-Object -First 1
        $kfd = if ($kf) { $kf.data } else { $null }
        $kfOk = $kfd -and ($kfd.getCode -eq 'E_SECRET_DECRYPT') -and
            ($kfd.setCode -eq 'E_SECRET_DECRYPT') -and ($kfd.clearCode -eq 'E_SECRET_DECRYPT')
        if ($kfOk) { Write-Pass 'native-secrets corrupted key fails closed (get/set/clear E_SECRET_DECRYPT)' }
        else { Write-Fail 'native-secrets corrupted key' (($kf | ConvertTo-Json -Depth 6 -Compress)) }
        $kfAfter = if (Test-Path -LiteralPath $kfKey) { [IO.File]::ReadAllText($kfKey, [Text.Encoding]::UTF8) } else { '' }
        if ($kfAfter -ceq $garbage) { Write-Pass 'native-secrets corrupted key file preserved for diagnosis' }
        else { Write-Fail 'native-secrets corrupted key preserved' 'key.dat was modified' }
        if (Wait-ProcessExit $proc 8) {} else { Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

# ---------------------------------------------------------------------------
# M4: host.dialog + host.fs handles
# ---------------------------------------------------------------------------
function Invoke-NativeM4Test {
    $mainDir = Join-Path $root 'examples\app_host\tests\native-m4'
    $cancelDir = Join-Path $root 'examples\app_host\tests\native-m4-cancel'
    $runDir = New-RunDir 'native-m4'
    $pathsRoot = Join-Path $runDir 'paths'
    $dlgDir = Join-Path $runDir 'dlg'
    $picked = Join-Path $dlgDir 'picked'
    $outsideDir = Join-Path $runDir 'outside'
    $dataDir = Join-Path $pathsRoot 'native-m4\data'
    $saved = @{}
    $proc = $null
    try {
        New-Item -ItemType Directory -Force -Path $dlgDir, $picked, (Join-Path $picked 'sub'), $outsideDir, $dataDir | Out-Null
        $utf8NoBom = [Text.UTF8Encoding]::new($false)
        [IO.File]::WriteAllText((Join-Path $dlgDir 'selected.txt'), 'hello-selected-v1', $utf8NoBom)
        $configText = '{"ok":true,"name":"m4"}'
        [IO.File]::WriteAllText((Join-Path $picked 'sub\config.json'), $configText, $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $picked 'cancel-target.txt'), 'original-cancel-data', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $dataDir 'cancel-target.txt'), 'original-cancel-data', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $dataDir 'cancel-mid.txt'), 'original-mid-data', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $outsideDir 'outside.txt'), 'outside-secret', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $dataDir 'sample.txt'), 'sample-data-v1', $utf8NoBom)
        $junction = Join-Path $picked 'escape'
        New-Item -ItemType Junction -Path $junction -Target $outsideDir | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $dlgDir /setintegritylevel '(OI)(CI)Low' | Out-Null
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }

        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
            AGAVE_HOST_TEST_DIALOG = $dlgDir
        } $saved

        # 1) normal dialog + fs handle flow
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $mainDir $report (Join-Path $runDir 'out1.txt') (Join-Path $runDir 'err1.txt') @('--outside=' + $outsideDir)
        $r = @(Read-JsonLines $report) | Where-Object { $_.tag -eq 'native-m4' } | Select-Object -First 1
        if (-not $r) {
            Write-Fail 'native-m4 report' "missing report (exited=$($proc.HasExited))"
        } else {
            $d = $r.data
            $errs = @($d.errors)
            if (($d.hasDialog -eq $true) -and ($d.hasFsRoot -eq $true) -and ($d.realm -eq 'view')) {
                Write-Pass 'native-m4 dialog + fs global surfaces'
            } else { Write-Fail 'native-m4 surfaces' ($r | ConvertTo-Json -Depth 6 -Compress) }

            $f = $d.file
            $fileOk = ($f.canceled -eq $false) -and ($f.kind -eq 'file') -and
                ($f.path -ieq (Join-Path $dlgDir 'selected.txt')) -and ($f.pathReadOnly -eq $true) -and
                ($f.noList -eq $true) -and ($f.noWatch -eq $true) -and
                ($f.initialText -eq 'hello-selected-v1') -and ($f.bytesOk -eq $true) -and
                ($f.statKind -eq 'file') -and ($f.statSize -eq 17) -and
                ($f.appendOk -eq $true) -and ($f.textAfterAppend -eq 'hello-selected-v1-tail') -and
                ($f.writeOk -eq $true) -and ($f.textAfterWrite -eq 'file-final-v3') -and
                ($f.binOk -eq $true) -and ($f.closeOk -eq $true) -and
                ($f.afterCloseCode -eq 'E_HANDLE_CLOSED') -and ($f.secondCloseCode -eq 'E_HANDLE_CLOSED')
            if ($fileOk) { Write-Pass 'native-m4 file handle select/readText/readBytes/stat/append/write/close' }
            else { Write-Fail 'native-m4 file handle' (($f | ConvertTo-Json -Depth 6 -Compress)) }

            $fo = $d.folder
            $subNames = @($fo.listNames)
            $folderOk = ($fo.canceled -eq $false) -and ($fo.kind -eq 'directory') -and
                ($fo.path -ieq $picked) -and ($fo.pathReadOnly -eq $true) -and
                ($subNames -contains 'sub') -and ($subNames -contains 'escape') -and
                ($fo.subKind -eq 'directory') -and ($fo.subConfig -eq '{"ok":true,"name":"m4"}') -and
                ($fo.createdOk -eq $true) -and ($fo.textAfterAppend -eq 'dir-write-ok+app') -and
                ($fo.closeOk -eq $true) -and ($fo.afterCloseCode -eq 'E_HANDLE_CLOSED')
            if ($folderOk) { Write-Pass 'native-m4 folder handle list/stat/relative read+write+append/close' }
            else { Write-Fail 'native-m4 folder handle' (($fo | ConvertTo-Json -Depth 6 -Compress)) }

            $escOk = ($fo.missingWriteCode -eq 'E_NOT_FOUND') -and ($fo.dotDotCode -eq 'E_CAPABILITY') -and
                ($fo.backslashDotDotCode -eq 'E_CAPABILITY') -and ($fo.absCode -eq 'E_CAPABILITY') -and
                ($fo.junctionReadCode -eq 'E_CAPABILITY') -and
                ($fo.junctionWriteCode -eq 'E_CAPABILITY') -and
                ($fo.junctionListCode -eq 'E_CAPABILITY') -and
                ($fo.junctionStatCode -eq 'E_CAPABILITY')
            if ($escOk) { Write-Pass 'native-m4 escape guards: .., absolute, drive, junction read/write/list/stat rejected' }
            else { Write-Fail 'native-m4 escape guards' ($fo | ConvertTo-Json -Depth 6 -Compress) }

            $dr = $d.dataRoot
            $dataOk = ($dr.kind -eq 'directory') -and ($dr.path -ieq $dataDir) -and
                ($dr.sampleText -eq 'sample-data-v1') -and ($dr.writeOk -eq $true) -and
                ($dr.statKind -eq 'file') -and ($dr.listHas -eq $true)
            if ($dataOk) { Write-Pass 'native-m4 fs.root(data) sandboxed list/stat/read/write' }
            else { Write-Fail 'native-m4 fs.root(data)' ($dr | ConvertTo-Json -Depth 6 -Compress) }

            $cancelOk = ($dr.hasAbort -eq $true) -and ($dr.cancelCode -eq 'E_CANCELLED') -and
                ($dr.cancelText -eq 'original-cancel-data') -and
                ($dr.midCancelCode -eq 'E_CANCELLED') -and ($dr.midCancelSize -eq 17)
            if ($cancelOk) { Write-Pass 'native-m4 AbortSignal cancels queued and in-flight writes, stops writing' }
            else { Write-Fail 'native-m4 write cancellation' ($dr | ConvertTo-Json -Depth 6 -Compress) }

            $watchOk = ($dr.watchCount -ge 1) -and ($dr.watchOffOk -eq $true) -and
                ($null -ne $dr.watchOffCount) -and ($dr.watchCount -eq $dr.watchOffCount) -and
                ($dr.lastWatchId -is [double] -or $dr.lastWatchId -is [int] -or $dr.lastWatchId -is [long])
            if ($watchOk) { Write-Pass 'native-m4 directory watch emits change, unsubscribe stops events' }
            else { Write-Fail 'native-m4 watch' ($dr | ConvertTo-Json -Depth 6 -Compress) }

            $sv = $d.save
            $saveOk = ($sv.canceled -eq $false) -and ($sv.kind -eq 'file') -and
                ($sv.path -ieq (Join-Path $dlgDir 'saved.txt')) -and ($sv.pathReadOnly -eq $true) -and
                ($sv.writeOk -eq $true) -and ($sv.text -eq 'saved-by-dialog')
            if ($saveOk) { Write-Pass 'native-m4 saveFile handle creates/writes new file' }
            else { Write-Fail 'native-m4 saveFile' ($sv | ConvertTo-Json -Depth 6 -Compress) }

            if ($errs.Count -eq 0) { Write-Pass 'native-m4 no unexpected step errors' }
            else { Write-Fail 'native-m4 step errors' ($errs -join ';') }

            # on-disk results
            $diskDetail = @()
            if ([IO.File]::ReadAllText((Join-Path $dlgDir 'selected.txt'), $utf8NoBom) -ne 'file-final-v3') { $diskDetail += 'selected.txt' }
            if ([IO.File]::ReadAllText((Join-Path $picked 'created-by-dir.txt'), $utf8NoBom) -ne 'dir-write-ok+app') { $diskDetail += 'created-by-dir.txt' }
            if ([IO.File]::ReadAllText((Join-Path $dlgDir 'saved.txt'), $utf8NoBom) -ne 'saved-by-dialog') { $diskDetail += 'saved.txt' }
            if ([IO.File]::ReadAllText((Join-Path $dataDir 'from-app.txt'), $utf8NoBom) -ne 'root-write-ok') { $diskDetail += 'from-app.txt' }
            if ([IO.File]::ReadAllText((Join-Path $dataDir 'cancel-target.txt'), $utf8NoBom) -ne 'original-cancel-data') { $diskDetail += 'cancel-target.txt' }
            if ((Get-Item -LiteralPath (Join-Path $dataDir 'cancel-mid.txt')).Length -ne 17) { $diskDetail += 'cancel-mid-size' }
            if (-not (Test-Path -LiteralPath (Join-Path $dataDir 'watch-file.txt'))) { $diskDetail += 'watch-file.txt' }
            if (-not (Test-Path -LiteralPath (Join-Path $dataDir 'watch-after-off.txt'))) { $diskDetail += 'watch-after-off.txt' }
            if (Test-Path -LiteralPath (Join-Path $outsideDir 'evil.txt')) { $diskDetail += 'outside-evil' }
            if ([IO.File]::ReadAllText((Join-Path $outsideDir 'outside.txt'), $utf8NoBom) -ne 'outside-secret') { $diskDetail += 'outside.txt' }
            if ($diskDetail.Count -eq 0) { Write-Pass 'native-m4 disk results match and outside root untouched' }
            else { Write-Fail 'native-m4 disk results' ($diskDetail -join ',') }
        }
        $exited1 = Wait-ProcessExit $proc 8
        if ($exited1 -and $proc.ExitCode -eq 0) { Write-Pass 'native-m4 exits cleanly' }
        else { Write-Fail 'native-m4 exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 2) dialog cancel returns {canceled:true} without throwing for all three methods
        $cancelReport = Join-Path $runDir 'cancel.jsonl'
        Set-Item Env:AGAVE_HOST_TEST_DIALOG 'cancel'
        $proc = Start-NativeFixtureProcess $cancelDir $cancelReport (Join-Path $runDir 'out2.txt') (Join-Path $runDir 'err2.txt')
        $cr = @(Read-JsonLines $cancelReport) | Where-Object { $_.tag -eq 'native-m4-cancel' } | Select-Object -First 1
        $cd = if ($cr) { $cr.data } else { $null }
        $cancelAll = $cd -and ($cd.hasDialog -eq $true) -and (@($cd.errors).Count -eq 0) -and
            ($cd.openFile.canceled -eq $true) -and (@($cd.openFile.keys) -join ',' -eq 'canceled') -and
            ($cd.openFolder.canceled -eq $true) -and (@($cd.openFolder.keys) -join ',' -eq 'canceled') -and
            ($cd.saveFile.canceled -eq $true) -and (@($cd.saveFile.keys) -join ',' -eq 'canceled')
        if ($cancelAll) { Write-Pass 'native-m4 dialog cancel returns {canceled:true} for openFile/openFolder/saveFile' }
        else { Write-Fail 'native-m4 dialog cancel' (($cr | ConvertTo-Json -Depth 6 -Compress)) }
        if (Wait-ProcessExit $proc 8) {} else { Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeMainM4Test {
    $appDir = Join-Path $root 'examples\app_host\tests\native-main-m4'
    $runDir = New-RunDir 'native-main-m4'
    $pathsRoot = Join-Path $runDir 'paths'
    $dlgDir = Join-Path $runDir 'dlg'
    $picked = Join-Path $dlgDir 'picked'
    $saved = @{}
    $proc = $null
    try {
        New-Item -ItemType Directory -Force -Path $picked | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $dlgDir /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
            AGAVE_HOST_TEST_DIALOG = $dlgDir
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $appDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $deadline = (Get-Date).AddSeconds(25)
        while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
            if (@(Read-JsonLines $report) | Where-Object { $_.tag -eq 'native-main-m4' }) { Start-Sleep -Milliseconds 250; break }
            Start-Sleep -Milliseconds 150
        }
        $lines = @(Read-JsonLines $report)
        $main = $lines | Where-Object { $_.tag -eq 'native-main-m4' } | Select-Object -First 1
        $child = $lines | Where-Object { $_.tag -eq 'm4-child' } | Select-Object -First 1
        if (-not $main -or -not $child) {
            Write-Fail 'native-main-m4 reports' ("main={0} child={1}" -f [bool]$main, [bool]$child)
        } else {
            $md = $main.data
            $cd = $child.data
            $okChild = ($cd.realm -eq 'view') -and ($cd.kind -eq 'directory') -and
                ($cd.watchStarted -eq $true) -and ($null -eq $cd.error)
            if ($okChild) { Write-Pass 'native-main-m4 child dialog folder handle + watch started' }
            else { Write-Fail 'native-main-m4 child report' ($child | ConvertTo-Json -Depth 6 -Compress) }

            $okInvalid = ($md.realm -eq 'app') -and ($md.currentIsNull -eq $true) -and
                ($md.opened -eq $true) -and ($md.childClosed -eq $true) -and
                ($md.listCode -eq 'E_HANDLE_CLOSED') -and ($md.parentListOk -eq $true) -and
                (@($md.errors).Count -eq 0) -and ($md.childHandleId -eq $cd.handleId)
            if ($okInvalid) { Write-Pass 'native-main-m4 child window close invalidates its handles, parent handle stays valid' }
            else { Write-Fail 'native-main-m4 invalidation' ($main | ConvertTo-Json -Depth 6 -Compress) }
        }
        $exited = Wait-ProcessExit $proc 10
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-main-m4 exits cleanly' }
        else { Write-Fail 'native-main-m4 exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM5Test {
    $saved = @{}
    $proc = $null
    try {
        # 1) no main realm: provided-service lookup fails explicitly
        $noMainDir = Join-Path $root 'examples\app_host\tests\native-m5-nomain'
        $runDir = New-RunDir 'native-m5-nomain'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = (Join-Path $runDir 'paths')
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $noMainDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $r = @(Read-JsonLines $report) | Where-Object { $_.tag -eq 'native-m5-nomain' } | Select-Object -First 1
        if (-not $r) {
            Write-Fail 'native-m5-nomain report' "missing report (exited=$($proc.HasExited))"
        } elseif ($r.data.realm -eq 'view' -and $r.data.code -eq 'E_SERVICE_NOT_FOUND') {
            Write-Pass 'native-m5-nomain missing service returns E_SERVICE_NOT_FOUND without App Realm'
        } else {
            Write-Fail 'native-m5-nomain' ($r | ConvertTo-Json -Depth 6 -Compress)
        }
        if ((Wait-ProcessExit $proc 8) -and $proc.ExitCode -eq 0) { Write-Pass 'native-m5-nomain exits cleanly' }
        else { Write-Fail 'native-m5-nomain exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 2) method capability whitelist in a manifest with no main realm
        $noCapDir = Join-Path $root 'examples\app_host\tests\native-m5-nocap'
        $runDir = New-RunDir 'native-m5-nocap'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = (Join-Path $runDir 'paths')
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $noCapDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $r = @(Read-JsonLines $report) | Where-Object { $_.tag -eq 'native-m5-nocap' } | Select-Object -First 1
        if (-not $r) {
            Write-Fail 'native-m5-nocap report' "missing report (exited=$($proc.HasExited))"
        } else {
            $d = $r.data
            $okCap = ($d.realm -eq 'view') -and
                ($d.queryAllowedCode -eq 'E_SERVICE_NOT_FOUND') -and
                ($d.otherMethodLocalCode -eq 'E_CAPABILITY') -and
                ($d.eventLocalCode -eq 'E_CAPABILITY') -and
                ($d.otherMethodHostCode -eq 'E_CAPABILITY')
            if ($okCap) { Write-Pass 'native-m5-nocap services capability whitelist enforced locally and by host' }
            else { Write-Fail 'native-m5-nocap capability' ($r | ConvertTo-Json -Depth 6 -Compress) }
        }
        if ((Wait-ProcessExit $proc 8) -and $proc.ExitCode -eq 0) { Write-Pass 'native-m5-nocap exits cleanly' }
        else { Write-Fail 'native-m5-nocap exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 3) main + view + restricted child end-to-end services contract
        $appDir = Join-Path $root 'examples\app_host\tests\native-main-m5'
        $runDir = New-RunDir 'native-main-m5'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = (Join-Path $runDir 'paths')
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $appDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $deadline = (Get-Date).AddSeconds(25)
        while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
            $seen = @(Read-JsonLines $report)
            $hasRoot = [bool]($seen | Where-Object { $_.tag -eq 'm5-root' })
            $hasChild = [bool]($seen | Where-Object { $_.tag -eq 'm5-child-final' })
            $hasLate = [bool]($seen | Where-Object { $_.tag -eq 'm5-main-late' })
            if ($hasRoot -and $hasChild -and $hasLate) { Start-Sleep -Milliseconds 350; break }
            Start-Sleep -Milliseconds 150
        }
        $lines = @(Read-JsonLines $report)
        $rootRep = $lines | Where-Object { $_.tag -eq 'm5-root' } | Select-Object -First 1
        $childRep = $lines | Where-Object { $_.tag -eq 'm5-child-final' } | Select-Object -First 1
        $initRep = $lines | Where-Object { $_.tag -eq 'm5-main-init' } | Select-Object -First 1
        $lateRep = $lines | Where-Object { $_.tag -eq 'm5-main-late' } | Select-Object -First 1
        if (-not $rootRep -or -not $childRep -or -not $initRep -or -not $lateRep) {
            Write-Fail 'native-main-m5 reports' ("root={0} child={1} init={2} late={3}" -f [bool]$rootRep, [bool]$childRep, [bool]$initRep, [bool]$lateRep)
        } else {
            $rd = $rootRep.data
            $cd = $childRep.data
            $id = $initRep.data
            $ld = $lateRep.data
            $errs = @($rd.errors)

            $okSurface = ($rd.realm -eq 'view') -and ($rd.hasProxy -eq $true) -and
                ($rd.queryOk -eq $true) -and ($rd.queryDate -eq '2026-12-28') -and
                ($rd.queryEcho -eq '2026-12-28')
            if ($okSurface) { Write-Pass 'native-main-m5 view proxy query roundtrip' }
            else { Write-Fail 'native-main-m5 query' ($rootRep | ConvertTo-Json -Depth 6 -Compress) }

            $okErrors = ($rd.missingServiceCode -eq 'E_SERVICE_NOT_FOUND') -and
                ($rd.missingMethodCode -eq 'E_SERVICE_NOT_FOUND') -and
                ($rd.plainErrorCode -eq 'E_SERVICE') -and
                ($rd.hostErrorCode -eq 'E_IO') -and
                ($rd.invalidTimeoutCode -eq 'E_BAD_ARG') -and
                ($rd.badEventEmitCode -eq 'E_BAD_ARG')
            if ($okErrors) { Write-Pass 'native-main-m5 missing service/method and handler error normalization' }
            else { Write-Fail 'native-main-m5 error contract' ("missingSvc={0} missingMethod={1} plain={2} host={3} timeout={4} badEvent={5}" -f $rd.missingServiceCode, $rd.missingMethodCode, $rd.plainErrorCode, $rd.hostErrorCode, $rd.invalidTimeoutCode, $rd.badEventEmitCode) }

            $okProvide = ($id.realm -eq 'app') -and ($id.duplicateCode -eq 'E_SERVICE_EXISTS') -and
                ($id.invalidMethodCode -eq 'E_BAD_ARG') -and ($id.emptyServiceCode -eq 'E_BAD_ARG') -and
                ($ld.lateProvided -eq $true) -and ($null -eq $ld.lateError)
            if ($okProvide) { Write-Pass 'native-main-m5 provide validation (duplicate/empty/invalid) and dynamic provide' }
            else { Write-Fail 'native-main-m5 provide' ("dup={0} invalid={1} empty={2} late={3} lateErr={4}" -f $id.duplicateCode, $id.invalidMethodCode, $id.emptyServiceCode, $ld.lateProvided, $ld.lateError) }

            $okLate = ($rd.lateBeforeCode -eq 'E_SERVICE_NOT_FOUND') -and ($rd.lateAfterValue -eq 'late-pong')
            if ($okLate) { Write-Pass 'native-main-m5 dynamic provide visible after initial E_SERVICE_NOT_FOUND' }
            else { Write-Fail 'native-main-m5 late provide' ("before={0} after={1}" -f $rd.lateBeforeCode, $rd.lateAfterValue) }

            $okProgress = ($rd.progressCount -eq 1) -and ($rd.progressLastDone -eq 5) -and
                ($rd.progressAfterOffCount -eq 1)
            if ($okProgress) { Write-Pass 'native-main-m5 progress events coalesced to latest and unsubscribe works' }
            else { Write-Fail 'native-main-m5 progress coalescing' ("count={0} last={1} afterOff={2}" -f $rd.progressCount, $rd.progressLastDone, $rd.progressAfterOffCount) }

            $okCancelTimeout = ($rd.cancelCode -eq 'E_CANCELLED') -and ($rd.timeoutCode -eq 'E_TIMEOUT')
            if ($okCancelTimeout) { Write-Pass 'native-main-m5 abort signal -> E_CANCELLED, timeoutMs -> E_TIMEOUT' }
            else { Write-Fail 'native-main-m5 cancel/timeout' ("cancel={0} timeout={1}" -f $rd.cancelCode, $rd.timeoutCode) }

            $abortLine = @($lines | Where-Object { $_.tag -eq 'm5-main-abort' })
            $abortTags = @($abortLine | ForEach-Object { $_.data.tag })
            $okAbort = ($abortTags -contains 'cancel') -and ($abortTags -contains 'timeout') -and
                ($abortTags -contains 'dispose')
            if ($okAbort) { Write-Pass 'native-main-m5 handler receives abort and stops (cancel/timeout/dispose)' }
            else { Write-Fail 'native-main-m5 handler abort' ("tags={0}" -f ($abortTags -join ',')) }

            $uiOk = ($rd.uiTicks -ge 3) -and ($rd.uiElapsed -ge 150) -and
                ($rd.uiResult.ok -eq $true) -and ($rd.uiResult.tag -eq 'ui')
            if ($uiOk) { Write-Pass 'native-main-m5 slow handler does not block UI (view timer kept ticking)' "ticks=$($rd.uiTicks) elapsed=$($rd.uiElapsed)" }
            else { Write-Fail 'native-main-m5 UI responsiveness' ("ticks={0} elapsed={1} result={2}" -f $rd.uiTicks, $rd.uiElapsed, ($rd.uiResult | ConvertTo-Json -Compress)) }

            $okDispose = ($rd.disposePendingCode -eq 'E_SERVICE_NOT_FOUND') -and
                ($rd.disposeAfterCode -eq 'E_SERVICE_NOT_FOUND')
            if ($okDispose) { Write-Pass 'native-main-m5 dispose rejects pending and subsequent calls with E_SERVICE_NOT_FOUND' }
            else { Write-Fail 'native-main-m5 dispose' ("pending={0} after={1}" -f $rd.disposePendingCode, $rd.disposeAfterCode) }

            $ticks = @($cd.ticks)
            $okChild = ($cd.realm -eq 'view') -and ($cd.queryDate -eq 'child-date') -and
                ($cd.restrictedLocal -eq 'E_CAPABILITY') -and
                ($cd.restrictedHost -eq 'E_CAPABILITY') -and
                ($cd.restrictedEventLocal -eq 'E_CAPABILITY') -and
                ($ticks.Count -eq 1) -and ([int]$ticks[0] -eq 1) -and
                ($null -eq $cd.error)
            if ($okChild) { Write-Pass 'native-main-m5 restricted child capability enforced; child receives tick 1; closed child receives no later events' }
            else { Write-Fail 'native-main-m5 child' ($childRep | ConvertTo-Json -Depth 6 -Compress) }

            $rootTicks = @($rd.rootTicks)
            $okBroadcast = ($rd.childReady -eq $true) -and ($rd.childClosed -eq $true) -and
                ($rootTicks -contains 1) -and ($rootTicks -contains 99) -and
                ($rootTicks -contains 100) -and ($rd.childPostCloseTicksReceived -eq $true) -and
                ($errs.Count -eq 0)
            if ($okBroadcast) { Write-Pass 'native-main-m5 broadcast to all windows before close; root continues after child close' }
            else { Write-Fail 'native-main-m5 broadcast/close' ("ready={0} closed={1} ticks={2} postClose={3} errors={4}" -f $rd.childReady, $rd.childClosed, ($rootTicks -join ','), $rd.childPostCloseTicksReceived, ($errs -join ',')) }
        }
        $exited = Wait-ProcessExit $proc 12
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-main-m5 exits cleanly' }
        else { Write-Fail 'native-main-m5 exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM6aTest {
    $saved = @{}
    $proc = $null
    $proc2 = $null
    try {
        # 1) before-quit can prevent quit; later quit can wait asynchronously via ctx.wait
        $dir = Join-Path $root 'examples\app_host\tests\native-m6a-quit-prevent'
        $runDir = New-RunDir 'native-m6a-quit-prevent'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 10
        $lines = @(Read-JsonLines $report)
        $bq = @($lines | Where-Object { $_.tag -eq 'm6a-before-quit' })
        $prev = $lines | Where-Object { $_.tag -eq 'm6a-prevented' } | Select-Object -First 1
        $waitDone = $lines | Where-Object { $_.tag -eq 'm6a-wait-done' } | Select-Object -First 1
        $viewReady = $lines | Where-Object { $_.tag -eq 'm6a-view-ready' } | Select-Object -First 1
        $afterHb = $false
        if ($prev) {
            $afterHb = [bool]($lines | Where-Object {
                $_.tag -eq 'm6a-hb' -and ([int64]$_.data.at -gt ([int64]$prev.data.at + 150))
            } | Select-Object -First 1)
        }
        $logPath = Join-Path (Join-Path $pathsRoot 'native-m6a-quit-prevent') 'logs\host.log'
        $log = if (Test-Path -LiteralPath $logPath) { Get-Content -LiteralPath $logPath -Raw } else { '' }
        $okPrevent = ($bq.Count -eq 2) -and ($bq[0].data.n -eq 1) -and ($bq[1].data.n -eq 2) -and
            [bool]$prev -and [bool]$waitDone -and $afterHb -and
            [bool]$viewReady -and ($viewReady.data.hasLifecycle -eq $true)
        if ($okPrevent) { Write-Pass 'native-m6a before-quit preventDefault keeps app running and interactive; ctx.wait delays exit' }
        else { Write-Fail 'native-m6a quit prevent/wait' ("count={0} prev={1} wait={2} afterHb={3}" -f $bq.Count, [bool]$prev, [bool]$waitDone, $afterHb) }
        $okStates = ($log -match '\[lifecycle\] state running->quitting reason=host\.app\.quit') -and
            ($log -match '\[lifecycle\] state quitting->running before-quit prevented source=app') -and
            ($log -match '\[lifecycle\] state quitting->waiting-tasks') -and
            ($log -match '\[lifecycle\] state waiting-tasks->destroying') -and
            ($log -match '\[lifecycle\] state destroying->exited')
        if ($okStates) { Write-Pass 'native-m6a state machine transition logs are ordered and explicit' }
        else { Write-Fail 'native-m6a state transition logs' $log.Substring([Math]::Max(0, $log.Length - 1200)) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6a quit-prevent exits cleanly after allowed quit' }
        else { Write-Fail 'native-m6a quit-prevent exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 2) manifest quitTimeoutMs bounds before-quit wait; warn logged before forced exit
        $dir = Join-Path $root 'examples\app_host\tests\native-m6a-quit-timeout'
        $runDir = New-RunDir 'native-m6a-quit-timeout'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 8
        $sw.Stop()
        $lines = @(Read-JsonLines $report)
        $bq = $lines | Where-Object { $_.tag -eq 'm6a-timeout-before-quit' } | Select-Object -First 1
        $logPath = Join-Path (Join-Path $pathsRoot 'native-m6a-quit-timeout') 'logs\host.log'
        $log = if (Test-Path -LiteralPath $logPath) { Get-Content -LiteralPath $logPath -Raw } else { '' }
        $okTimeout = [bool]$bq -and ($bq.data.reason -eq 'host.app.quit') -and
            ($log -match '\[lifecycle\] warn before-quit timeout after 350ms; continuing quit') -and
            ($sw.ElapsedMilliseconds -lt 4000)
        if ($okTimeout) { Write-Pass 'native-m6a before-quit timeout warns and continues using quitTimeoutMs' "elapsedMs=$($sw.ElapsedMilliseconds)" }
        else { Write-Fail 'native-m6a quit timeout' ("bq={0} elapsed={1} logTail={2}" -f [bool]$bq, $sw.ElapsedMilliseconds, $log.Substring([Math]::Max(0, $log.Length - 800))) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6a timeout fixture exits cleanly' }
        else { Write-Fail 'native-m6a timeout exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 3) WM_QUERYENDSESSION enters the same quit state machine
        if (-not ('AgaveWinMsg' -as [type])) {
            Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class AgaveWinMsg {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)]
  public static extern IntPtr SendMessageTimeout(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam, uint fuFlags, uint uTimeout, out IntPtr lpdwResult);
}
'@
        }
        $dir = Join-Path $root 'examples\app_host\tests\native-m6a-system'
        $runDir = New-RunDir 'native-m6a-system'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $deadline = (Get-Date).AddSeconds(5)
        while ((Get-Date) -lt $deadline) {
            $lines = @(Read-JsonLines $report)
            if ($lines | Where-Object { $_.tag -eq 'm6a-system-view-ready' }) { break }
            Start-Sleep -Milliseconds 100
        }
        $hwnd = [IntPtr]::Zero
        for ($i = 0; $i -lt 20 -and $hwnd -eq [IntPtr]::Zero; ++$i) {
            $proc.Refresh()
            $hwnd = $proc.MainWindowHandle
            if ($hwnd -eq [IntPtr]::Zero) { Start-Sleep -Milliseconds 100 }
        }
        $res = [IntPtr]::Zero
        $sent = [AgaveWinMsg]::SendMessageTimeout($hwnd, 0x0011, [IntPtr]::Zero, [IntPtr]::Zero, 2, 3000, [ref]$res)
        $exited = Wait-ProcessExit $proc 8
        $lines = @(Read-JsonLines $report)
        $bq = $lines | Where-Object { $_.tag -eq 'm6a-system-before-quit' } | Select-Object -First 1
        $logPath = Join-Path (Join-Path $pathsRoot 'native-m6a-system') 'logs\host.log'
        $log = if (Test-Path -LiteralPath $logPath) { Get-Content -LiteralPath $logPath -Raw } else { '' }
        $okSys = ($hwnd -ne [IntPtr]::Zero) -and ($sent -and $sent.ToInt64() -ne 0) -and ($res.ToInt64() -eq 1) -and
            [bool]$bq -and ($bq.data.reason -eq 'wm-queryendsession') -and
            ($log -match '\[lifecycle\] WM_QUERYENDSESSION') -and
            ($log -match '\[lifecycle\] state running->quitting reason=wm-queryendsession')
        if ($okSys) { Write-Pass 'native-m6a WM_QUERYENDSESSION routed through before-quit state machine' }
        else { Write-Fail 'native-m6a WM_QUERYENDSESSION' ("hwnd={0} sent={1} res={2} bq={3}" -f $hwnd, $sent, $res, ($bq | ConvertTo-Json -Depth 5 -Compress)) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6a system-shutdown fixture exits cleanly' }
        else { Write-Fail 'native-m6a system exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 4) singleInstance: second launch forwards args/cwd and exits without a duplicate window
        $dir = Join-Path $root 'examples\app_host\tests\native-m6a-single'
        $runDir = New-RunDir 'native-m6a-single'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report1 = Join-Path $runDir 'report1.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report1 (Join-Path $runDir 'out1.txt') (Join-Path $runDir 'err1.txt') @('firstarg')
        $ready = $null
        $deadline = (Get-Date).AddSeconds(6)
        while ((Get-Date) -lt $deadline) {
            $ready = @(Read-JsonLines $report1) | Where-Object { $_.tag -eq 'm6a-single-ready' } | Select-Object -First 1
            if ($ready) { break }
            Start-Sleep -Milliseconds 100
        }
        $okReady = [bool]$ready -and ($ready.data.singleInstance -eq $true) -and (@($ready.data.args) -contains 'firstarg')
        if ($okReady) { Write-Pass 'native-m6a singleInstance first instance owns lock' }
        else { Write-Fail 'native-m6a singleInstance ready' ($ready | ConvertTo-Json -Depth 5 -Compress) }

        $report2 = Join-Path $runDir 'report2.jsonl'
        $env:AGAVE_HOST_TEST_REPORT = $report2
        $argList2 = @(('"{0}"' -f $dir), 'second', '--flag')
        $proc2 = Start-Process -FilePath $exe -ArgumentList $argList2 -WorkingDirectory $root -PassThru `
            -RedirectStandardOutput (Join-Path $runDir 'out2.txt') -RedirectStandardError (Join-Path $runDir 'err2.txt')
        $exited2 = Wait-ProcessExit $proc2 8
        if ($exited2 -and $proc2.ExitCode -eq 0) { Write-Pass 'native-m6a second instance forwards and exits 0' }
        else { Write-Fail 'native-m6a second instance exit' "exited=$($proc2.HasExited) code=$($proc2.ExitCode)"; Stop-TestProcess $proc2 }

        $secondRep = $null
        $deadline = (Get-Date).AddSeconds(5)
        while ((Get-Date) -lt $deadline) {
            $secondRep = @(Read-JsonLines $report1) | Where-Object { $_.tag -eq 'm6a-second-instance' } | Select-Object -First 1
            if ($secondRep) { break }
            Start-Sleep -Milliseconds 100
        }
        $expectedCwd = (Resolve-Path -LiteralPath $root).Path.TrimEnd('\')
        $actualCwd = if ($secondRep) { [string]$secondRep.data.cwd } else { '' }
        $args2 = if ($secondRep) { @($secondRep.data.args) } else { @() }
        $cwdOk = $actualCwd.Replace('/','\').TrimEnd('\').ToLowerInvariant() -eq $expectedCwd.ToLowerInvariant()
        $logPath = Join-Path (Join-Path $pathsRoot 'native-m6a-single') 'logs\host.log'
        $log = if (Test-Path -LiteralPath $logPath) { Get-Content -LiteralPath $logPath -Raw } else { '' }
        $createdCount = ([regex]::Matches($log, 'host window created id=')).Count
        $firstAlive = -not $proc.HasExited
        $okForward = [bool]$secondRep -and ($args2 -contains 'second') -and ($args2 -contains '--flag') -and
            $cwdOk -and $firstAlive -and ($createdCount -eq 1)
        if ($okForward) { Write-Pass 'native-m6a second-instance delivered argv/cwd; first instance stays single-window' }
        else { Write-Fail 'native-m6a second-instance delivery' ("rep={0} cwd={1} expected={2} firstAlive={3} windows={4}" -f ($secondRep | ConvertTo-Json -Depth 5 -Compress), $actualCwd, $expectedCwd, $firstAlive, $createdCount) }
        Stop-TestProcess $proc

        # 5) singleInstance:false does not lock; lifecycle capability is required for listeners
        $dir = Join-Path $root 'examples\app_host\tests\native-m6a-nosingle'
        $runDir = New-RunDir 'native-m6a-nosingle'
        $pathsRoot1 = Join-Path $runDir 'paths1'
        $pathsRoot2 = Join-Path $runDir 'paths2'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot1
        } $saved
        $report1 = Join-Path $runDir 'report1.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report1 (Join-Path $runDir 'out1.txt') (Join-Path $runDir 'err1.txt')
        $env:AGAVE_HOST_PATHS_ROOT = $pathsRoot2
        $report2 = Join-Path $runDir 'report2.jsonl'
        $proc2 = Start-NativeFixtureProcess $dir $report2 (Join-Path $runDir 'out2.txt') (Join-Path $runDir 'err2.txt')
        $r1 = @(Read-JsonLines $report1) | Where-Object { $_.tag -eq 'm6a-nosingle-ready' } | Select-Object -First 1
        $r2 = @(Read-JsonLines $report2) | Where-Object { $_.tag -eq 'm6a-nosingle-ready' } | Select-Object -First 1
        $okMulti = [bool]$r1 -and [bool]$r2 -and (-not $proc.HasExited) -and (-not $proc2.HasExited) -and
            ($r1.data.deniedCode -eq 'E_CAPABILITY') -and ($r2.data.deniedCode -eq 'E_CAPABILITY')
        if ($okMulti) { Write-Pass 'native-m6a singleInstance:false allows second instance; lifecycle capability enforced' }
        else { Write-Fail 'native-m6a no-single/capability' ("r1={0} r2={1} alive1={2} alive2={3}" -f ($r1 | ConvertTo-Json -Depth 4 -Compress), ($r2 | ConvertTo-Json -Depth 4 -Compress), (-not $proc.HasExited), (-not $proc2.HasExited)) }
        Stop-TestProcess $proc
        Stop-TestProcess $proc2
    } finally {
        Stop-TestProcess $proc
        Stop-TestProcess $proc2
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM6bTest {
    $saved = @{}
    $proc = $null
    $pathsRoot1 = ''
    try {
        # 1) host.native: undeclared / traversal / extension are denied from main;
        #    declared addon loads in App Realm and its callback runs; View has no host.native.
        $srcApp = Join-Path $root 'examples\app_host\tests\native-m6b-native'
        $runDir = New-RunDir 'native-m6b-native'
        $pathsRoot = Join-Path $runDir 'paths'
        $appCopy = Join-Path $runDir 'app'
        Copy-Item -LiteralPath $srcApp -Destination $appCopy -Recurse
        $gcc = (Get-Command gcc -ErrorAction SilentlyContinue)
        if (-not $gcc) {
            $candidate = Join-Path 'C:\msys64\mingw64\bin' 'gcc.exe'
            if (Test-Path -LiteralPath $candidate) { $gcc = Get-Item -LiteralPath $candidate }
        }
        if (-not $gcc) { throw 'gcc not found for building the M6b native addon test fixture' }
        $dllA = Join-Path $root '3rdparty\ant\lib\antjsb.dll.a'
        $addonOut = Join-Path $appCopy 'm6b_test.node'
        & $gcc.Source -shared -O2 (Join-Path $appCopy 'addon\m6b_addon.c') $dllA -o $addonOut 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $addonOut)) {
            Write-Fail 'native-m6b addon build' 'gcc failed to build m6b_test.node'
        } else {
            Set-TestEnv @{
                AGAVE_HOST_TEST_API = '1'
                AGAVE_APP_NO_DIALOG = '1'
                AGAVE_HOST_PATHS_ROOT = $pathsRoot
            } $saved
            $report = Join-Path $runDir 'report.jsonl'
            $proc = Start-NativeFixtureProcess $appCopy $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
            $exited = Wait-ProcessExit $proc 10
            $lines = @(Read-JsonLines $report)
            $res = $lines | Where-Object { $_.tag -eq 'm6b-native-result' } | Select-Object -First 1
            $view = $lines | Where-Object { $_.tag -eq 'm6b-native-view' } | Select-Object -First 1
            $viewRaw = $lines | Where-Object { $_.tag -eq 'm6b-native-view-raw' } | Select-Object -First 1
            $okNative = [bool]$res -and ($res.data.unlisted -eq 'E_NATIVE_DENIED') -and
                ($res.data.traversal -eq 'E_NATIVE_DENIED') -and ($res.data.badExt -eq 'E_NATIVE_DENIED') -and
                ($res.data.loaded -eq $true) -and ($res.data.value -eq 'native-ok') -and ($res.data.ping -eq 'pong')
            if ($okNative) { Write-Pass 'native-m6b host.native whitelist/path checks and load callback' }
            else { Write-Fail 'native-m6b host.native main result' ($res | ConvertTo-Json -Depth 5 -Compress) }
            $okView = [bool]$view -and [bool]$viewRaw -and
                ($view.data.nativeType -eq 'undefined') -and ($view.data.tasksType -eq 'undefined') -and
                ($viewRaw.data.code -eq 'E_NATIVE_DENIED')
            if ($okView) { Write-Pass 'native-m6b View has no host.native/host.tasks projection and raw native call is denied' }
            else { Write-Fail 'native-m6b View projection' ("view={0} raw={1}" -f ($view | ConvertTo-Json -Depth 4 -Compress), ($viewRaw | ConvertTo-Json -Depth 4 -Compress)) }
            if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6b native fixture exits cleanly' }
            else { Write-Fail 'native-m6b native exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
        }

        # 2) host.tasks: run/register/wait/list, coalesced progress, quit cancel + wait
        $dir = Join-Path $root 'examples\app_host\tests\native-m6b-tasks'
        $runDir = New-RunDir 'native-m6b-tasks'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 10
        $lines = @(Read-JsonLines $report)
        $basic = $lines | Where-Object { $_.tag -eq 'm6b-tasks-basic' } | Select-Object -First 1
        $missing = $lines | Where-Object { $_.tag -eq 'm6b-tasks-wait-missing' } | Select-Object -First 1
        $beforeQuit = $lines | Where-Object { $_.tag -eq 'm6b-task-before-quit' } | Select-Object -First 1
        $aborted = $lines | Where-Object { $_.tag -eq 'm6b-task-aborted' } | Select-Object -First 1
        $cleanup = $lines | Where-Object { $_.tag -eq 'm6b-task-cleanup-done' } | Select-Object -First 1
        $waitRej = $lines | Where-Object { $_.tag -eq 'm6b-task-wait-rejected' } | Select-Object -First 1
        $view = $lines | Where-Object { $_.tag -eq 'm6b-tasks-view' } | Select-Object -First 1
        $quickEv = if ($basic) { @($basic.data.quickEvents) } else { @() }
        $manualEv = if ($basic) { @($basic.data.manualEvents) } else { @() }
        $statuses = if ($basic) { @($basic.data.statuses) } else { @() }
        $okBasic = [bool]$basic -and ($basic.data.quickValue -eq 42) -and ($basic.data.manualValue -eq 'manual-result') -and
            ($quickEv.Count -ge 1) -and ($quickEv.Count -le 2) -and ($quickEv[-1] -eq 'c') -and ($quickEv -notcontains 'a') -and
            ($manualEv.Count -eq 1) -and ($manualEv[0].step -eq 1) -and
            ($statuses -contains 'quick-task:done') -and ($statuses -contains 'manual-task:done') -and
            [bool]$missing -and ($missing.data.code -eq 'E_BAD_ARG')
        if ($okBasic) { Write-Pass 'native-m6b host.tasks run/register/wait/list and coalesced progress' }
        else { Write-Fail 'native-m6b tasks basic' ("basic={0} missing={1}" -f ($basic | ConvertTo-Json -Depth 6 -Compress), ($missing | ConvertTo-Json -Depth 4 -Compress)) }
        $okViewTasks = [bool]$view -and ($view.data.tasksType -eq 'undefined')
        if ($okViewTasks) { Write-Pass 'native-m6b View has no host.tasks projection' }
        else { Write-Fail 'native-m6b View tasks projection' ($view | ConvertTo-Json -Depth 4 -Compress) }

        $abEv = if ($aborted) { @($aborted.data.events) } else { @() }
        $okQuitTask = [bool]$beforeQuit -and ($beforeQuit.data.status -eq 'running') -and
            [bool]$aborted -and ($aborted.data.aborted -eq $true) -and
            ($abEv.Count -eq 2) -and ($abEv[0] -eq 3) -and ($abEv[1] -eq 4) -and
            [bool]$cleanup -and ([int64]$cleanup.data.elapsedMs -gt 450) -and
            [bool]$waitRej -and ($waitRej.data.status -eq 'cancelled') -and ($waitRej.data.code -eq 'E_CANCELLED')
        if ($okQuitTask) { Write-Pass 'native-m6b running task receives abort on quit and finishes cleanup before exit' }
        else { Write-Fail 'native-m6b task quit coordination' ("before={0} aborted={1} cleanup={2} waitRej={3}" -f ($beforeQuit | ConvertTo-Json -Depth 5 -Compress), ($aborted | ConvertTo-Json -Depth 5 -Compress), ($cleanup | ConvertTo-Json -Depth 5 -Compress), ($waitRej | ConvertTo-Json -Depth 5 -Compress)) }
        $logPath = Join-Path (Join-Path $pathsRoot 'native-m6b-tasks') 'logs\host.log'
        $log = if (Test-Path -LiteralPath $logPath) { Get-Content -LiteralPath $logPath -Raw } else { '' }
        $idxCancel = $log.IndexOf('[lifecycle] waiting-tasks cancel requested active=1')
        $idxEnd = $log.IndexOf('[task] end id=t3 status=cancelled')
        $idxDestroy = $log.IndexOf('[lifecycle] state waiting-tasks->destroying')
        $okOrder = ($idxCancel -ge 0) -and ($idxEnd -gt $idxCancel) -and ($idxDestroy -gt $idxEnd) -and
            ($log -notmatch 'warn task wait timeout')
        if ($okOrder) { Write-Pass 'native-m6b lifecycle waits for task end without timeout warn and logs order' }
        else { Write-Fail 'native-m6b task lifecycle log order' ("cancel={0} end={1} destroy={2}" -f $idxCancel, $idxEnd, $idxDestroy) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6b tasks fixture exits cleanly' }
        else { Write-Fail 'native-m6b tasks exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 3) host.tasks timeout: handler ignores abort; warn after quitTimeoutMs then exit
        $dir = Join-Path $root 'examples\app_host\tests\native-m6b-task-timeout'
        $runDir = New-RunDir 'native-m6b-task-timeout'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 8
        $sw.Stop()
        $lines = @(Read-JsonLines $report)
        $started = $lines | Where-Object { $_.tag -eq 'm6b-timeout-started' } | Select-Object -First 1
        $logPath = Join-Path (Join-Path $pathsRoot 'native-m6b-task-timeout') 'logs\host.log'
        $log = if (Test-Path -LiteralPath $logPath) { Get-Content -LiteralPath $logPath -Raw } else { '' }
        $okTimeout = [bool]$started -and ($sw.ElapsedMilliseconds -lt 4000) -and
            ($log -match '\[lifecycle\] waiting-tasks cancel requested active=1') -and
            ($log -match '\[lifecycle\] warn task wait timeout after 350ms active=1; continuing quit') -and
            ($log -match '\[lifecycle\] state waiting-tasks->destroying')
        if ($okTimeout) { Write-Pass 'native-m6b stubborn task times out with warn and continues quit' "elapsedMs=$($sw.ElapsedMilliseconds)" }
        else { Write-Fail 'native-m6b task timeout' ("started={0} elapsed={1} logTail={2}" -f [bool]$started, $sw.ElapsedMilliseconds, $log.Substring([Math]::Max(0, $log.Length - 800))) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6b task-timeout fixture exits cleanly' }
        else { Write-Fail 'native-m6b task-timeout exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 4) host.log: writes <logs>/<appId>.log, levels, View lines, rotation, host.log untouched
        $dir = Join-Path $root 'examples\app_host\tests\native-m6b-log'
        $runDir = New-RunDir 'native-m6b-log'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 10
        $lines = @(Read-JsonLines $report)
        $levels = $lines | Where-Object { $_.tag -eq 'm6b-log-levels-done' } | Select-Object -First 1
        $batch = $lines | Where-Object { $_.tag -eq 'm6b-log-batch-done' } | Select-Object -First 1
        $logPathRes = $lines | Where-Object { $_.tag -eq 'm6b-log-path' } | Select-Object -First 1
        $viewDone = $lines | Where-Object { $_.tag -eq 'm6b-log-view-done' } | Select-Object -First 1
        $logsDir = Join-Path (Join-Path $pathsRoot 'native-m6b-log') 'logs'
        $expectedLogs = $logsDir.TrimEnd('\')
        $actualLogs = if ($logPathRes) { ([string]$logPathRes.data.logs).TrimEnd('\') } else { '' }
        $appLog = Join-Path $logsDir 'native-m6b-log.log'
        $appLog1 = Join-Path $logsDir 'native-m6b-log.log.1'
        $hostLog = Join-Path $logsDir 'host.log'
        $okPath = [bool]$levels -and [bool]$batch -and ($batch.data.count -eq 70) -and [bool]$viewDone -and
            $actualLogs.ToLowerInvariant() -eq $expectedLogs.ToLowerInvariant()
        if ($okPath) { Write-Pass 'native-m6b host.log writes to host.paths.logs and accepts app/view lines' }
        else { Write-Fail 'native-m6b host.log levels/path' ("levels={0} batch={1} view={2} path={3} expected={4}" -f [bool]$levels, [bool]$batch, [bool]$viewDone, $actualLogs, $expectedLogs) }
        $allApp = ''
        if (Test-Path -LiteralPath $appLog) { $allApp += (Get-Content -LiteralPath $appLog -Raw -Encoding utf8) }
        if (Test-Path -LiteralPath $appLog1) { $allApp += (Get-Content -LiteralPath $appLog1 -Raw -Encoding utf8) }
        $rotated = (Test-Path -LiteralPath $appLog) -and (Test-Path -LiteralPath $appLog1) -and
            ((Get-Item -LiteralPath $appLog1).Length -gt 200000)
        $okContent = $rotated -and
            ($allApp -match '\[INFO\] app hello-info') -and
            ($allApp -match '\[WARN\] app hello-warn') -and
            ($allApp -match '\[ERROR\] app hello-error') -and
            ($allApp -match '\[INFO\] view #1 view-log-line') -and
            ($allApp -match '\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3} \[(INFO|WARN|ERROR)\] (app|view #\d+) ')
        if ($okContent) { Write-Pass 'native-m6b host.log levels/view tags and rotation backup .log.1 created' }
        else {
            $tail = $allApp.Substring([Math]::Max(0, $allApp.Length - 800))
            Write-Fail 'native-m6b host.log content/rotation' ("rotated={0} hasInfo={1} hasView={2} tail={3}" -f $rotated, ($allApp -match 'hello-info'), ($allApp -match 'view-log-line'), $tail)
        }
        $hostLogText = if (Test-Path -LiteralPath $hostLog) { Get-Content -LiteralPath $hostLog -Raw } else { '' }
        $okHostLog = ($hostLogText -match 'host window created id=') -and ($hostLogText -notmatch 'hello-info')
        if ($okHostLog) { Write-Pass 'native-m6b host.log stays separate from existing host.log' }
        else { Write-Fail 'native-m6b host.log separation' ('hostLogExists=' + (Test-Path -LiteralPath $hostLog)) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6b log fixture exits cleanly' }
        else { Write-Fail 'native-m6b log exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 5) undeclared tasks/log/native capabilities are denied (including raw broker calls)
        $dir = Join-Path $root 'examples\app_host\tests\native-m6b-deny'
        $runDir = New-RunDir 'native-m6b-deny'
        $pathsRoot = Join-Path $runDir 'paths'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 8
        $lines = @(Read-JsonLines $report)
        $deny = $lines | Where-Object { $_.tag -eq 'm6b-deny-result' } | Select-Object -First 1
        $okDeny = [bool]$deny -and ($deny.data.tasks -eq 'E_CAPABILITY') -and ($deny.data.log -eq 'E_CAPABILITY') -and
            ($deny.data.native -eq 'E_NATIVE_DENIED') -and ($deny.data.rawTasks -eq 'E_CAPABILITY') -and
            ($deny.data.rawLog -eq 'E_CAPABILITY')
        if ($okDeny) { Write-Pass 'native-m6b undeclared tasks/log/native capabilities are denied on app and raw broker paths' }
        else { Write-Fail 'native-m6b deny result' ($deny | ConvertTo-Json -Depth 5 -Compress) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m6b deny fixture exits cleanly' }
        else { Write-Fail 'native-m6b deny exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM7Test {
    $saved = @{}
    $proc = $null
    try {
        # 1) directory mutation: mkdir / copy / rename / move / remove + guards
        $mainDir = Join-Path $root 'examples\app_host\tests\native-m7-fs-mutate'
        $runDir = New-RunDir 'native-m7-fs-mutate'
        $pathsRoot = Join-Path $runDir 'paths'
        $dataDir = Join-Path $pathsRoot 'native-m7-fs-mutate\data'
        $outsideDir = Join-Path $runDir 'outside'
        $treeDir = Join-Path $dataDir 'tree'
        New-Item -ItemType Directory -Force -Path $dataDir, $treeDir, $outsideDir | Out-Null
        $utf8NoBom = [Text.UTF8Encoding]::new($false)
        [IO.File]::WriteAllText((Join-Path $dataDir 'sample.txt'), 'mut-sample', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $treeDir 'file.txt'), 'tree-data', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $outsideDir 'outside.txt'), 'outside-secret', $utf8NoBom)
        New-Item -ItemType Junction -Path (Join-Path $treeDir 'link') -Target $outsideDir | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $mainDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 10
        $lines = @(Read-JsonLines $report)
        $res = $lines | Where-Object { $_.tag -eq 'm7-fs-mutate' } | Select-Object -First 1
        if (-not $res) {
            Write-Fail 'native-m7 fs mutate report' "missing report (exited=$($proc.HasExited) code=$($proc.ExitCode))"
        } else {
            $d = $res.data
            $s = $d.steps
            $errs = @($d.errors)
            $initNames = @($s.initialNames)
            $finalNames = @($s.finalNames)
            $basicOk = ($s.rootKind -eq 'directory') -and ($initNames -contains 'sample.txt') -and ($initNames -contains 'tree') -and
                ($s.mkdirKind -eq 'directory') -and ($s.mkdirDupCode -eq 'E_CONFLICT') -and
                ($s.mkdirDotDotCode -eq 'E_CAPABILITY') -and ($s.mkdirMissingParentCode -eq 'E_NOT_FOUND') -and
                ($s.mkdirEmptyCode -eq 'E_BAD_ARG')
            if ($basicOk) { Write-Pass 'native-m7 fs.mkdir creates directory and rejects duplicate/escape/missing-parent/empty' }
            else { Write-Fail 'native-m7 mkdir' ($s | ConvertTo-Json -Depth 6 -Compress) }

            $copyOk = ($s.copyKind -eq 'directory') -and ($s.copyAText -eq 'alpha') -and ($s.copyBText -eq 'beta') -and
                ($s.copyIntoSelfCode -eq 'E_CAPABILITY') -and ($s.copyExistsCode -eq 'E_CONFLICT')
            if ($copyOk) { Write-Pass 'native-m7 fs.copy copies directory tree and rejects self-descendant/existing destination' }
            else { Write-Fail 'native-m7 copy' (($s | Select-Object *Copy*,*AText*,*BText*,*Self*,*Exists* | ConvertTo-Json -Depth 5 -Compress)) }

            $moveOk = ($s.renameKind -eq 'file') -and ($s.renameSize -eq 5) -and ($s.renameAText -eq 'alpha') -and
                ($s.oldNameCode -eq 'E_NOT_FOUND') -and ($s.moveKind -eq 'file') -and ($s.movedBText -eq 'beta') -and
                ($s.renameDirKind -eq 'directory') -and ($s.renamedDirText -eq 'gamma') -and
                ($s.moveIntoSelfCode -eq 'E_CAPABILITY') -and ($s.renameExistsCode -eq 'E_CONFLICT') -and
                ($s.renameMissingSrcCode -eq 'E_NOT_FOUND')
            if ($moveOk) { Write-Pass 'native-m7 fs.rename/fs.move rename files and directories and reject self/existing/missing' }
            else { Write-Fail 'native-m7 rename/move' ($s | ConvertTo-Json -Depth 5 -Compress) }

            $removeOk = ($s.removeCopyResult -eq $true) -and ($s.removedCopyStatCode -eq 'E_NOT_FOUND') -and
                ($s.removeWorkResult -eq $true) -and ($s.removedWorkStatCode -eq 'E_NOT_FOUND') -and
                ($s.removeMovedResult -eq $true) -and ($s.removedMovedStatCode -eq 'E_NOT_FOUND') -and
                ($s.removeEmptyCode -eq 'E_BAD_ARG') -and ($s.removeDotDotCode -eq 'E_CAPABILITY') -and
                ($s.removeMissingCode -eq 'E_NOT_FOUND')
            if ($removeOk) { Write-Pass 'native-m7 fs.remove deletes files and directory trees recursively with guards' }
            else { Write-Fail 'native-m7 remove' (($s | Select-Object *remove*,*Remove*,*removed* | ConvertTo-Json -Depth 5 -Compress)) }

            $reparseOk = ($s.junctionReadCode -eq 'E_CAPABILITY') -and ($s.removeTreeCode -eq 'E_CAPABILITY') -and
                ($s.treeStillKind -eq 'directory') -and ($s.copyTreeCode -eq 'E_CAPABILITY') -and
                ($s.treeCopyStatCode -eq 'E_NOT_FOUND') -and ($s.removeLinkCode -eq 'E_CAPABILITY') -and
                ($s.renameLinkCode -eq 'E_CAPABILITY') -and ($s.moveLinkCode -eq 'E_CAPABILITY') -and
                ($s.mkdirThroughLinkCode -eq 'E_CAPABILITY')
            if ($reparseOk) { Write-Pass 'native-m7 fs mutations reject junctions/reparse points without touching outside or leaving partial copies' }
            else { Write-Fail 'native-m7 reparse guards' ($s | ConvertTo-Json -Depth 5 -Compress) }

            $closeOk = ($s.closeOk -eq $true) -and ($s.afterCloseCode -eq 'E_HANDLE_CLOSED') -and
                ($finalNames -contains 'sample.txt') -and ($finalNames -contains 'tree') -and
                ($finalNames -notcontains 'work') -and ($finalNames -notcontains 'work_copy') -and
                ($finalNames -notcontains 'moved_sub') -and ($finalNames -notcontains 'tree_copy')
            if ($closeOk) { Write-Pass 'native-m7 fs handle close rejects mutations and final tree matches expectations' }
            else { Write-Fail 'native-m7 close/final names' ("close={0} after={1} names={2}" -f $s.closeOk, $s.afterCloseCode, ($finalNames -join ',')) }

            $diskOk = (Test-Path -LiteralPath (Join-Path $outsideDir 'outside.txt')) -and
                ([IO.File]::ReadAllText((Join-Path $outsideDir 'outside.txt'), $utf8NoBom) -eq 'outside-secret') -and
                (Test-Path -LiteralPath (Join-Path $treeDir 'file.txt')) -and
                (-not (Test-Path -LiteralPath (Join-Path $dataDir 'tree_copy'))) -and
                (-not (Test-Path -LiteralPath (Join-Path $outsideDir 'renamed_link'))) -and
                (-not (Test-Path -LiteralPath (Join-Path $outsideDir 'moved_link'))) -and
                (-not (Test-Path -LiteralPath (Join-Path $outsideDir 'sub')))
            if ($diskOk) { Write-Pass 'native-m7 on-disk state: outside untouched, source tree intact, no partial copy' }
            else { Write-Fail 'native-m7 on-disk state' ("outsideExists={0}" -f (Test-Path -LiteralPath (Join-Path $outsideDir 'outside.txt'))) }

            if ($errs.Count -eq 0) { Write-Pass 'native-m7 no unexpected step errors' }
            else { Write-Fail 'native-m7 step errors' ($errs -join ';') }
            if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m7 fs-mutate fixture exits cleanly' }
            else { Write-Fail 'native-m7 fs-mutate exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
        }

        # 2) fs mutation capabilities are opt-in on both local and raw broker paths
        $dir = Join-Path $root 'examples\app_host\tests\native-m7-fs-deny'
        $runDir = New-RunDir 'native-m7-fs-deny'
        $pathsRoot = Join-Path $runDir 'paths'
        $dataDir = Join-Path $pathsRoot 'native-m7-fs-deny\data'
        New-Item -ItemType Directory -Force -Path $dataDir | Out-Null
        [IO.File]::WriteAllText((Join-Path $dataDir 'sample.txt'), 'sample-deny', $utf8NoBom)
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 8
        $lines = @(Read-JsonLines $report)
        $deny = $lines | Where-Object { $_.tag -eq 'm7-fs-deny' } | Select-Object -First 1
        $okDeny = [bool]$deny -and ($deny.data.local -eq 'E_CAPABILITY') -and ($deny.data.raw -eq 'E_CAPABILITY') -and
            ($deny.data.rawRemove -eq 'E_CAPABILITY') -and ($deny.data.hasLocal -eq $false) -and
            ($deny.data.hasRaw -eq $false) -and ($deny.data.sampleText -eq 'sample-deny') -and
            (-not (Test-Path -LiteralPath (Join-Path $dataDir 'local-dir'))) -and
            (-not (Test-Path -LiteralPath (Join-Path $dataDir 'raw-dir'))) -and
            (Test-Path -LiteralPath (Join-Path $dataDir 'sample.txt'))
        if ($okDeny) { Write-Pass 'native-m7 fs mutation methods require explicit capability on local and raw broker paths' }
        else { Write-Fail 'native-m7 fs deny' ($deny | ConvertTo-Json -Depth 5 -Compress) }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m7 fs-deny fixture exits cleanly' }
        else { Write-Fail 'native-m7 fs-deny exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM9AppResourceTest {
    $saved = @{}
    $proc = $null
    try {
        # 1) allow fixture: staged copy with a generated bundled db + junction escape
        $src = Join-Path $root 'examples\app_host\tests\native-m9-app-resource'
        $runDir = New-RunDir 'native-m9-app-resource'
        $appDir = Join-Path $runDir 'app'
        $outside = Join-Path $runDir 'outside'
        New-Item -ItemType Directory -Force -Path $appDir, $outside | Out-Null
        Copy-Item -Path (Join-Path $src '*') -Destination $appDir -Recurse -Force
        New-Item -ItemType Directory -Force -Path (Join-Path $appDir 'assets\db') | Out-Null
        [IO.File]::WriteAllText((Join-Path $outside 'secret.txt'), 'outside-secret', [Text.UTF8Encoding]::new($false))
        New-Item -ItemType Junction -Path (Join-Path $appDir 'assets\link') -Target $outside | Out-Null

        $dbPath = Join-Path $appDir 'assets\db\tvboxo.db'
        $dbSize = 3 * 1024 * 1024
        $pattern = New-Object byte[] 256
        for ($j = 0; $j -lt 256; $j++) { $pattern[$j] = ($j * 31 + 7) % 256 }
        $dbBytes = New-Object byte[] $dbSize
        $dbSum = 0L
        for ($i = 0; $i -lt $dbSize; $i++) {
            $b = $pattern[$i -band 255]
            $dbBytes[$i] = $b
            $dbSum += $b
        }
        [IO.File]::WriteAllBytes($dbPath, $dbBytes)

        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $appDir /setintegritylevel '(OI)(CI)Low' | Out-Null
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $appDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 12
        $lines = @(Read-JsonLines $report)
        $view = $lines | Where-Object { $_.tag -eq 'm9-app-resource' } | Select-Object -First 1
        $main = $lines | Where-Object { $_.tag -eq 'm9-app-resource-main' } | Select-Object -First 1

        if (-not $view) {
            Write-Fail 'native-m9 app resource report' "missing view report (exited=$($proc.HasExited) code=$($proc.ExitCode))"
        } else {
            $s = $view.data.steps
            $names = @($s.listNames)
            $readOk = (Test-SamePath $s.appPath $appDir) -and ($s.rootKind -eq 'directory') -and
                ($s.rootName -eq 'app') -and ($s.rootReadOnly -eq $true) -and
                ($names -contains 'app.manifest.json') -and ($names -contains 'assets') -and
                ($names -contains 'index.html') -and ($names -contains 'main.js') -and
                ($s.helloText.Trim() -eq 'm9-hello-package-resource') -and
                ($s.dbSize -eq $dbSize) -and ($s.dbSum -eq $dbSum) -and
                ($s.helloStatKind -eq 'file')
            if ($readOk) { Write-Pass 'native-m9 app root readable: list/readText/readBytes/stat + descriptor' }
            else { Write-Fail 'native-m9 app root read' ($s | ConvertTo-Json -Depth 6 -Compress) }

            $mutCodes = @('writeCode', 'appendCode', 'mkdirCode', 'removeCode', 'renameCode', 'moveCode', 'copyCode',
                'rawWriteCode', 'rawMkdirCode', 'rawRemoveCode', 'rawRenameCode', 'rawMoveCode', 'rawCopyCode')
            $badMut = @($mutCodes | Where-Object { $s.$_ -ne 'E_CAPABILITY' })
            if ($badMut.Count -eq 0) { Write-Pass 'native-m9 app root mutations rejected on local and raw broker paths' }
            else { Write-Fail 'native-m9 app root mutations' (($badMut | ForEach-Object { "$_=$($s.$_)" }) -join ';') }

            $escapeCodes = @('dotDotCode', 'driveCode', 'absoluteCode', 'junctionCode')
            $badEscape = @($escapeCodes | Where-Object { $s.$_ -ne 'E_CAPABILITY' })
            $finalNames = @($s.finalNames)
            $leaked = @('evil.txt', 'evil-dir', 'evil-dir2', 'renamed.txt', 'moved.txt', 'copied.txt',
                'renamed2.txt', 'moved2.txt', 'copied2.txt') | Where-Object { $finalNames -contains $_ }
            if ($badEscape.Count -eq 0 -and $leaked.Count -eq 0) {
                Write-Pass 'native-m9 app root rejects .. / drive / absolute / junction escape, no leaked entries'
            } else { Write-Fail 'native-m9 app root escape' ("escape={0} leaked={1}" -f ($badEscape -join ','), ($leaked -join ',')) }

            $resExpected = Join-Path $pathsRoot 'native-m9-app-resource\resources'
            $resOk = Test-SamePath $s.resources $resExpected
            if ($resOk) { Write-Pass 'native-m9 host.paths.resources() still private writable resources dir' }
            else { Write-Fail 'native-m9 resources regression' "resources=$($s.resources) expected=$resExpected" }

            $diskOutside = (Test-Path -LiteralPath (Join-Path $outside 'secret.txt')) -and
                ([IO.File]::ReadAllText((Join-Path $outside 'secret.txt')) -eq 'outside-secret')
            $diskLeak = @('evil.txt', 'evil-dir', 'evil-dir2', 'renamed.txt', 'moved.txt', 'copied.txt',
                'renamed2.txt', 'moved2.txt', 'copied2.txt') |
                Where-Object { Test-Path -LiteralPath (Join-Path $appDir "assets\$_") }
            if ($diskOutside -and $diskLeak.Count -eq 0) { Write-Pass 'native-m9 on-disk: outside untouched, no mutation artifacts in package root' }
            else { Write-Fail 'native-m9 disk state' ("outside={0} leak={1}" -f $diskOutside, ($diskLeak -join ',')) }
        }

        if (-not $main) {
            Write-Fail 'native-m9 app realm report' "missing main report (exited=$($proc.HasExited))"
        } else {
            $m = $main.data
            $mainOk = (Test-SamePath $m.appPath $appDir) -and ($m.srcSize -eq $dbSize) -and ($m.dstSize -eq $dbSize) -and
                ($m.sizeMatch -eq $true) -and ($m.byteMatch -eq $true) -and
                (Test-SamePath $m.resources (Join-Path $pathsRoot 'native-m9-app-resource\resources'))
            if ($mainOk) { Write-Pass 'native-m9 main.js reads package root and copies bundled db to data dir with matching bytes' }
            else { Write-Fail 'native-m9 main.js copy' ($m | ConvertTo-Json -Depth 6 -Compress) }
            $dstDb = Join-Path $pathsRoot 'native-m9-app-resource\data\tvboxo.db'
            if ((Test-Path -LiteralPath $dstDb) -and ((Get-Item -LiteralPath $dstDb).Length -eq $dbSize)) {
                Write-Pass 'native-m9 copied db lands in private data dir'
            } else { Write-Fail 'native-m9 copied db on disk' "path=$dstDb" }
        }

        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m9 app-resource fixture exits cleanly' }
        else { Write-Fail 'native-m9 app-resource exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 2) deny fixture: paths.app / fs.root('app') require explicit capability
        $denySrc = Join-Path $root 'examples\app_host\tests\native-m9-app-resource-deny'
        $runDir2 = New-RunDir 'native-m9-app-resource-deny'
        $pathsRoot2 = Join-Path $runDir2 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot2 | Out-Null
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot2
        } $saved
        $report2 = Join-Path $runDir2 'report.jsonl'
        $proc = Start-NativeFixtureProcess $denySrc $report2 (Join-Path $runDir2 'out.txt') (Join-Path $runDir2 'err.txt')
        $exited2 = Wait-ProcessExit $proc 8
        $deny = @(Read-JsonLines $report2) | Where-Object { $_.tag -eq 'm9-app-resource-deny' } | Select-Object -First 1
        $okDeny = [bool]$deny -and ($deny.data.pathsLocal -eq 'E_CAPABILITY') -and ($deny.data.pathsRaw -eq 'E_CAPABILITY') -and
            ($deny.data.fsLocal -eq 'E_CAPABILITY') -and ($deny.data.fsRaw -eq 'E_CAPABILITY')
        if ($okDeny) { Write-Pass 'native-m9 paths.app / fs.root(app) require explicit capability on local and raw broker paths' }
        else { Write-Fail 'native-m9 deny' ($deny | ConvertTo-Json -Depth 5 -Compress) }
        if ($exited2 -and $proc.ExitCode -eq 0) { Write-Pass 'native-m9 app-resource-deny fixture exits cleanly' }
        else { Write-Fail 'native-m9 deny exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM9WindowTest {
    $appDir = Join-Path $root 'examples\app_host\tests\native-m9-window'
    $runDir = New-RunDir 'native-m9-window'
    $pathsRoot = Join-Path $runDir 'paths'
    New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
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
        $proc = Start-Process -FilePath $exe -ArgumentList @(('"{0}"' -f $appDir)) `
            -WorkingDirectory $root -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $deadline = (Get-Date).AddSeconds(25)
        while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
            $cur = @(Read-JsonLines $report)
            if (($cur | Where-Object { $_.tag -eq 'm9-after-close' }).Count -gt 0) { break }
            Start-Sleep -Milliseconds 150
        }
        $lines = @(Read-JsonLines $report)
        function Pick([string]$tag) { return ($lines | Where-Object { $_.tag -eq $tag } | Select-Object -First 1) }
        $handle = Pick 'm9-handle'
        $child = Pick 'm9-child-checks'
        $controls = Pick 'm9-controls'
        $after = Pick 'm9-after-close'

        if (-not ($handle -and $child -and $controls -and $after)) {
            Write-Fail 'native-m9 window reports' ("handle={0} child={1} controls={2} after={3} exited={4} code={5}" -f `
                [bool]$handle, [bool]$child, [bool]$controls, [bool]$after, $proc.HasExited, $proc.ExitCode)
            return
        }

        $hd = $handle.data
        $okHandle = ($hd.host -eq $true) -and ($hd.realm -eq 'app') -and ($hd.currentIsNull -eq $true) -and
            ($hd.handle.id -gt 0) -and ($hd.handle.idMatch -eq $true) -and
            ($hd.handle.windowId -eq $hd.handle.id) -and ($hd.handle.title.Length -gt 0) -and
            ($hd.handle.state.closed -eq $false)
        if ($okHandle) { Write-Pass 'native-m9 window open returns WindowHandle with id/windowId and initial state' }
        else { Write-Fail 'native-m9 window handle' ($handle | ConvertTo-Json -Depth 6 -Compress) }

        $cd = $child.data
        $childOk = ($cd.realm -eq 'view') -and ($cd.currentId -eq $hd.handle.id) -and
            ($cd.state.id -eq $cd.currentId) -and ($cd.titleCode -eq 'resolved') -and
            ($cd.getCode -eq 'E_CAPABILITY') -and ($cd.listCode -eq 'E_CAPABILITY') -and
            ($cd.minimizeCode -eq 'E_CAPABILITY') -and ($cd.openCode -eq 'E_CAPABILITY')
        if ($childOk) { Write-Pass 'native-m9 View: get/list/over-privilege controls rejected, own current usable' }
        else { Write-Fail 'native-m9 child checks' ($child | ConvertTo-Json -Depth 6 -Compress) }

        $st = $controls.data.steps
        $cid = $controls.data.childId
        $stateMachineOk = ($st.stateOpen.id -eq $cid) -and ($st.stateOpen.closed -eq $false) -and
            ($st.titleAfter.title -eq 'M9 Child Renamed') -and
            ($st.minimized.minimized -eq $true) -and ($st.maximized.maximized -eq $true) -and
            ($st.fullscreen.fullscreen -eq $true)
        if ($stateMachineOk) { Write-Pass 'native-m9 handle title/state/minimize/maximize/restore/focus/fullscreen state machine' }
        else { Write-Fail 'native-m9 handle state machine' ($controls | ConvertTo-Json -Depth 6 -Compress) }

        $browseOk = ($st.got.id -eq $cid) -and ($st.got.idMatch -eq $true) -and
            (@($st.listIds) -contains $cid) -and ($st.getBadCode -eq 'E_BAD_ARG')
        if ($browseOk) { Write-Pass 'native-m9 App Realm get(id)/list() returns handles, unknown id E_BAD_ARG' }
        else { Write-Fail 'native-m9 get/list' ($controls | ConvertTo-Json -Depth 6 -Compress) }

        $ad = $after.data
        $handleOwned = @($ad.handleEvents | Where-Object { $_.windowId -ne $cid })
        $closedEvt = @($ad.handleEvents | Where-Object { $_.name -eq 'closed' -and $_.windowId -eq $cid })
        $globalClosed = @($ad.globalEvents | Where-Object { $_.name -eq 'closed' -and $_.windowId -eq $cid })
        $closedErrOk = ($ad.stateClosed -eq 'E_HANDLE_CLOSED') -and ($ad.titleClosed -eq 'E_HANDLE_CLOSED') -and
            ($ad.closeClosed -eq 'E_HANDLE_CLOSED') -and ($ad.getClosed -eq 'E_HANDLE_CLOSED')
        if ($closedErrOk) { Write-Pass 'native-m9 closed handle calls return E_HANDLE_CLOSED' }
        else { Write-Fail 'native-m9 closed handle errors' ($after | ConvertTo-Json -Depth 6 -Compress) }

        $attribOk = ($handleOwned.Count -eq 0) -and ($closedEvt.Count -ge 1) -and ($globalClosed.Count -ge 1)
        if ($attribOk) { Write-Pass 'native-m9 handle events stay attributed to their own window' }
        else { Write-Fail 'native-m9 event attribution' ($after | ConvertTo-Json -Depth 6 -Compress) }

        if (@($ad.listIds) -notcontains $cid) { Write-Pass 'native-m9 list() drops the closed window' }
        else { Write-Fail 'native-m9 list after close' ($after | ConvertTo-Json -Depth 6 -Compress) }

        $exited = Wait-ProcessExit $proc 8
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m9 window fixture exits cleanly' }
        else { Write-Fail 'native-m9 window exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM10WebOriginTest {
    $saved = @{}
    $proc = $null
    $constOrigin = 'https://appassets.agave.invalid'
    try {
        # 1) origin fixture: static hosting + host.web.route + View/App boundaries
        $src = Join-Path $root 'examples\app_host\tests\native-m10-web-origin'
        $runDir = New-RunDir 'native-m10-web-origin'
        $appDir = Join-Path $runDir 'app'
        $outside = Join-Path $runDir 'outside'
        New-Item -ItemType Directory -Force -Path $appDir, $outside | Out-Null
        Copy-Item -Path (Join-Path $src '*') -Destination $appDir -Recurse -Force
        [IO.File]::WriteAllText((Join-Path $outside 'secret.txt'), 'outside-secret', [Text.UTF8Encoding]::new($false))
        New-Item -ItemType Junction -Path (Join-Path $appDir 'web\linkout') -Target $outside | Out-Null
        $bigPath = Join-Path $appDir 'web\big.bin'
        $fs = [IO.File]::Open($bigPath, 'Create', 'Write')
        $fs.SetLength(64MB + 1)
        $fs.Close()
        if ($script:lowIntegrity) {
            & $icacls $appDir /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $appDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 25
        $lines = @(Read-JsonLines $report)
        $main = $lines | Where-Object { $_.tag -eq 'm10-web-main' } | Select-Object -First 1
        $view = $lines | Where-Object { $_.tag -eq 'm10-web-view' } | Select-Object -First 1

        if (-not $main) {
            Write-Fail 'native-m10 main report' "missing m10-web-main report (exited=$($proc.HasExited) code=$($proc.ExitCode))"
        } else {
            $m = $main.data
            $mainOk = ($m.realm -eq 'app') -and ($m.origin -eq $constOrigin) -and ($m.hasRoute -eq 'function') -and
                ($m.unsubscribed -eq $true) -and ($m.routeAfterUnsub -eq 'resolved')
            if ($mainOk) { Write-Pass 'native-m10 App Realm: host.web.origin fixed, route register/unsubscribe usable' }
            else { Write-Fail 'native-m10 main basics' ($main | ConvertTo-Json -Depth 6 -Compress) }
            $err = $m.errors
            $regOk = ($null -eq $err.index) -and ($null -eq $err.api) -and ($null -eq $err.exact) -and ($null -eq $err.temp) -and
                ($err.duplicate -eq 'E_BUSY') -and ($err.badPattern -eq 'E_BAD_ARG') -and
                ($err.badWildcard -eq 'E_BAD_ARG') -and ($err.badHandler -eq 'E_BAD_ARG') -and
                ($err.badQueryPattern -eq 'E_BAD_ARG')
            if ($regOk) { Write-Pass 'native-m10 host.web.route validates patterns/handlers, duplicate E_BUSY' }
            else { Write-Fail 'native-m10 route validation' ($m.errors | ConvertTo-Json -Depth 5 -Compress) }
        }

        if (-not $view) {
            Write-Fail 'native-m10 view report' ("missing m10-web-view report (exited={0} code={1})" -f $proc.HasExited, $proc.ExitCode)
        } else {
            $v = $view.data
            $t = $v.tests
            $locOk = ($v.realm -eq 'view') -and ($v.origin -eq $constOrigin) -and ($v.hostWebOrigin -eq $constOrigin) -and
                ($v.protocol -eq 'https:') -and ($v.host -eq 'appassets.agave.invalid') -and
                ($v.staticSub -eq 'sub-ok') -and ($v.href -like "$constOrigin/*index.html*")
            if ($locOk) { Write-Pass 'native-m10 View loads at https://appassets.agave.invalid with static subresource' }
            else { Write-Fail 'native-m10 View location' ($v | Select-Object realm,host,protocol,origin,href,hostWebOrigin,staticSub | ConvertTo-Json -Depth 5 -Compress) }

            $viewDenyOk = ($t.viewRouteDenied.realm -eq 'view') -and ($t.viewRouteDenied.origin -eq $constOrigin) -and
                ($t.viewRouteDenied.routeCode -eq 'E_CAPABILITY')
            if ($viewDenyOk) { Write-Pass 'native-m10 View cannot register web routes (E_CAPABILITY)' }
            else { Write-Fail 'native-m10 View route denied' ($t.viewRouteDenied | ConvertTo-Json -Depth 5 -Compress) }

            $idx = $t.staticIndex
            $staticGetOk = ($idx.status -eq 200) -and ($idx.contentType -like 'text/html*') -and
                ($idx.cacheControl -eq 'no-cache') -and ($idx.text -like '*m10-web-origin-page*') -and
                ($idx.text -notlike '*route-shadow*')
            if ($staticGetOk) { Write-Pass 'native-m10 static GET: origin serves web.root, route for /index.html shadowed' }
            else { Write-Fail 'native-m10 static GET' ($idx | ConvertTo-Json -Depth 5 -Compress) }

            $hd = $t.staticHead
            $headOk = ($hd.status -eq 200) -and ($hd.text -eq '') -and ($hd.contentType -like 'text/html*') -and
                ($hd.cacheControl -eq 'no-cache') -and ($hd.contentLength -match '^\d+$') -and
                ([int64]$hd.contentLength -eq [int64]$hd.getLength) -and ([int64]$hd.contentLength -gt 0)
            if ($headOk) { Write-Pass 'native-m10 static HEAD: Content-Length set, no body, no-cache' }
            else { Write-Fail 'native-m10 static HEAD' ($hd | ConvertTo-Json -Depth 5 -Compress) }

            $subOk = ($t.staticSubDir.status -eq 200) -and ($t.staticSubDir.text -like '*m10-sub-index-marker*')
            if ($subOk) { Write-Pass 'native-m10 static directory maps to index.html' }
            else { Write-Fail 'native-m10 static dir index' ($t.staticSubDir | ConvertTo-Json -Depth 5 -Compress) }

            $missingOk = ($t.staticMissing.status -eq 404)
            if ($missingOk) { Write-Pass 'native-m10 static missing file returns 404' }
            else { Write-Fail 'native-m10 static 404' ($t.staticMissing | ConvertTo-Json -Depth 5 -Compress) }

            $guardOk = ($t.staticForbiddenBackslash.status -eq 403) -and ($t.staticForbiddenColon.status -eq 403) -and
                ($t.staticReparse.status -eq 403) -and ($t.staticTooLarge.status -eq 500)
            if ($guardOk) { Write-Pass 'native-m10 static rejects backslash/colon/junction escape (403) and >64MiB (500)' }
            else { Write-Fail 'native-m10 static guards' (($t | Select-Object staticForbiddenBackslash,staticForbiddenColon,staticReparse,staticTooLarge | ConvertTo-Json -Depth 5 -Compress)) }

            $exact = $t.exactPrecedence
            $exactOk = ($exact.status -eq 200) -and ($exact.json.route -eq 'exact')
            if ($exactOk) { Write-Pass 'native-m10 route matching: exact route beats /* prefix' }
            else { Write-Fail 'native-m10 exact precedence' ($exact | ConvertTo-Json -Depth 5 -Compress) }

            $echo = $t.echoPost
            $echoOk = ($echo.status -eq 201) -and ($echo.xRoute -eq 'echo') -and ($echo.xCustom -eq 'm10') -and
                ($echo.json.method -eq 'POST') -and ($echo.json.path -eq '/api/echo') -and
                ($echo.json.url -like '*x=1&x=2&k=v*') -and ($echo.json.query.x -eq '2') -and
                ($echo.json.query.k -eq 'v') -and ($echo.json.headers.'x-test' -eq 'AbC') -and
                ($echo.json.bodyIsBuffer -eq $true) -and ($echo.json.bodyText -eq 'hello-body') -and
                ($echo.json.bodyLen -eq 10)
            if ($echoOk) { Write-Pass 'native-m10 POST route: query merge, lower headers, Buffer body, status/headers passthrough' }
            else { Write-Fail 'native-m10 echo route' ($echo | ConvertTo-Json -Depth 6 -Compress) }

            $dec = $t.queryDecode
            $decOk = ($dec.status -eq 201) -and ($dec.json.query.q -eq 'a b') -and ($dec.json.query.enc -eq '爱')
            if ($decOk) { Write-Pass 'native-m10 request query decoding (+ as space, percent UTF-8)' }
            else { Write-Fail 'native-m10 query decode' ($dec | ConvertTo-Json -Depth 6 -Compress) }

            $bin = $t.binary
            $binOk = ($bin.status -eq 200) -and ($bin.contentType -eq 'application/octet-stream') -and
                ($bin.xBin -eq '1') -and (($bin.bytes -join ',') -eq '0,1,2,254,255')
            if ($binOk) { Write-Pass 'native-m10 binary route body (Uint8Array -> raw bytes) and custom headers' }
            else { Write-Fail 'native-m10 binary route' ($bin | ConvertTo-Json -Depth 6 -Compress) }

            $async = $t.asyncDelay
            $asyncOk = ($async.status -eq 200) -and ($async.json.delayed -eq $true) -and ($async.delta -ge 100)
            if ($asyncOk) { Write-Pass 'native-m10 async Promise handler response returns after delay' }
            else { Write-Fail 'native-m10 async route' ($async | ConvertTo-Json -Depth 6 -Compress) }

            $sync = $t.syncXhr
            $syncOk = ($sync.status -eq 200) -and ($sync.text -like '*"sync":true*')
            if ($syncOk) { Write-Pass 'native-m10 synchronous XHR to async virtual route completes' }
            else { Write-Fail 'native-m10 sync XHR' ($sync | ConvertTo-Json -Depth 5 -Compress) }

            $route404 = $t.route404
            $route404Ok = ($route404.apiMissing.status -eq 404) -and ($route404.unsubscribed.status -eq 404)
            if ($route404Ok) { Write-Pass 'native-m10 unmatched/route-404 and unsubscribed route return 404' }
            else { Write-Fail 'native-m10 route 404' ($route404 | ConvertTo-Json -Depth 6 -Compress) }

            $bad = $t.badStatus
            $badOk = ($bad.status -eq 500)
            if ($badOk) { Write-Pass 'native-m10 invalid route response status becomes 500' }
            else { Write-Fail 'native-m10 invalid route status' ($bad | ConvertTo-Json -Depth 5 -Compress) }

            $big = $t.requestTooLarge
            $bigOk = ($big.status -eq 413)
            if ($bigOk) { Write-Pass 'native-m10 route request body >1MiB rejected with 413' }
            else { Write-Fail 'native-m10 request limit' ($big | ConvertTo-Json -Depth 5 -Compress) }

            $st = $t.status
            $stOk = ($st.status -eq 200) -and ($st.json.shadowHit -eq 0) -and ($st.json.origin -eq $constOrigin)
            if ($stOk) { Write-Pass 'native-m10 static handler took priority over /index.html route (shadowHit=0)' }
            else { Write-Fail 'native-m10 static shadow status' ($st | ConvertTo-Json -Depth 5 -Compress) }
        }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m10 web-origin fixture exits cleanly' }
        else { Write-Fail 'native-m10 web-origin exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 2) deny fixture: missing web.route capability fails closed on local + raw broker paths
        $denySrc = Join-Path $root 'examples\app_host\tests\native-m10-web-deny'
        $runDir2 = New-RunDir 'native-m10-web-deny'
        $pathsRoot2 = Join-Path $runDir2 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot2 | Out-Null
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot2
        } $saved
        $report2 = Join-Path $runDir2 'report.jsonl'
        $proc = Start-NativeFixtureProcess $denySrc $report2 (Join-Path $runDir2 'out.txt') (Join-Path $runDir2 'err.txt')
        $exited2 = Wait-ProcessExit $proc 15
        $lines2 = @(Read-JsonLines $report2)
        $dm = $lines2 | Where-Object { $_.tag -eq 'm10-web-deny' } | Select-Object -First 1
        $dv = $lines2 | Where-Object { $_.tag -eq 'm10-web-deny-view' } | Select-Object -First 1
        $denyOk = [bool]$dm -and [bool]$dv -and ($dm.data.origin -eq $constOrigin) -and
            ($dm.data.routeType -eq 'function') -and ($dm.data.localCode -eq 'E_CAPABILITY') -and
            ($dm.data.rawCode -eq 'E_CAPABILITY') -and ($dv.data.realm -eq 'view') -and
            ($dv.data.origin -eq $constOrigin) -and ($dv.data.host -eq 'appassets.agave.invalid') -and
            ($dv.data.localCode -eq 'E_CAPABILITY') -and ($dv.data.rawCode -eq 'E_CAPABILITY')
        if ($denyOk) { Write-Pass 'native-m10 web route requires explicit capability + App Realm on local/raw broker paths' }
        else { Write-Fail 'native-m10 web deny' ("main={0} view={1}" -f ($dm | ConvertTo-Json -Depth 5 -Compress), ($dv | ConvertTo-Json -Depth 5 -Compress)) }
        if ($exited2 -and $proc.ExitCode -eq 0) { Write-Pass 'native-m10 web-deny fixture exits cleanly' }
        else { Write-Fail 'native-m10 web-deny exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 3) startup guard: web.root requires local view backend
        $runDir3 = New-RunDir 'native-m10-web-backend'
        $report3 = Join-Path $runDir3 'report.jsonl'
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGB_VIEW_BACKEND = 'process'
            AGAVE_HOST_PATHS_ROOT = (Join-Path $runDir3 'paths')
        } $saved
        $err3 = Join-Path $runDir3 'err.txt'
        $out3 = Join-Path $runDir3 'out.txt'
        $p3 = Start-Process -FilePath $exe -ArgumentList @(('"{0}"' -f (Join-Path $root 'examples\app_host\tests\native-m10-web-origin'))) `
            -WorkingDirectory $root -PassThru -RedirectStandardOutput $out3 -RedirectStandardError $err3
        $exited3 = Wait-ProcessExit $p3 8
        $err3Text = if (Test-Path -LiteralPath $err3) { Get-Content -LiteralPath $err3 -Raw -Encoding utf8 } else { '' }
        $guardBackendOk = $exited3 -and ($p3.ExitCode -ne 0) -and ($err3Text -like '*manifest web.root requires the local view backend*')
        if ($guardBackendOk) { Write-Pass 'native-m10 startup rejects AGB_VIEW_BACKEND=process when web.root is configured' }
        else { Write-Fail 'native-m10 startup backend guard' ("exited={0} code={1} err={2}" -f $p3.HasExited, $p3.ExitCode, $err3Text); Stop-TestProcess $p3 }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM7ShellTest {
    $saved = @{}
    $proc = $null
    $savedClipboard = $null
    $clipboardSaved = $false
    try {
        # 1) clipboard + shell APIs + manifest window appearance options
        $dir = Join-Path $root 'examples\app_host\tests\native-m7-shell'
        $runDir = New-RunDir 'native-m7-shell'
        $pathsRoot = Join-Path $runDir 'paths'
        $dataDir = Join-Path $pathsRoot 'native-m7-shell\data'
        New-Item -ItemType Directory -Force -Path $dataDir | Out-Null
        Copy-Item -LiteralPath (Join-Path $dir 'icon.png') -Destination (Join-Path $dataDir 'icon-target.png') -Force
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        try { $savedClipboard = Get-Clipboard -Raw -ErrorAction Stop; $clipboardSaved = $true } catch { $clipboardSaved = $false }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $exited = Wait-ProcessExit $proc 8
        $lines = @(Read-JsonLines $report)
        $res = $lines | Where-Object { $_.tag -eq 'm7-shell' } | Select-Object -First 1
        if (-not $res) {
            Write-Fail 'native-m7-shell report' "missing report (exited=$($proc.HasExited) code=$($proc.ExitCode))"
        } else {
            $d = $res.data
            $clipNow = ''
            try { $clipNow = (Get-Clipboard -Raw -ErrorAction Stop) } catch {}
            $iconPrefix = 'data:image/png;base64,'
            $iconOk = ($d.iconPrefix -eq $iconPrefix) -and ($d.iconLen -gt 100) -and
                ($d.iconDefaultPrefix -eq $iconPrefix) -and ($d.iconSmallPrefix -eq $iconPrefix)
            $iconErrorsOk = ($null -eq $d.iconMissing) -and
                ($d.iconRelative -eq 'E_BAD_ARG') -and ($d.iconBadSize -eq 'E_BAD_ARG') -and
                ($d.iconTooBig -eq 'E_BAD_ARG') -and ($d.iconBadOptions -eq 'E_BAD_ARG')
            $revealOk = ($d.revealMissing -eq $false) -and
                ($d.revealRelative -eq 'E_BAD_ARG') -and ($d.revealUnc -eq 'E_BAD_ARG') -and
                ($d.revealUrl -eq 'E_BAD_ARG') -and ($d.revealBadType -eq 'E_BAD_ARG')
            $clipOk = ($d.clipOk -eq $true) -and ($d.clipBad -eq 'E_BAD_ARG') -and
                (($clipNow -eq 'agave-clipboard-m7-probe') -or ($clipNow.Trim() -eq 'agave-clipboard-m7-probe'))
            $stateOk = ($d.state.visible -eq $true) -and ($d.state.width -eq 360) -and ($d.state.height -eq 240)
            if ($clipOk) { Write-Pass 'native-m7 host.clipboard.writeText writes text and rejects non-string' }
            else { Write-Fail 'native-m7 clipboard' ("clipOk={0} clipBad={1} clip={2}" -f $d.clipOk, $d.clipBad, $clipNow) }
            if ($iconOk) { Write-Pass 'native-m7 host.shell.getFileIcon returns PNG data URL for default/32/16 sizes' }
            else { Write-Fail 'native-m7 getFileIcon ok' (($d | Select-Object iconPrefix,iconLen,iconDefaultPrefix,iconSmallPrefix | ConvertTo-Json -Compress)) }
            if ($iconErrorsOk) { Write-Pass 'native-m7 getFileIcon returns null for missing and E_BAD_ARG for bad path/size/options' }
            else { Write-Fail 'native-m7 getFileIcon errors' (($d | Select-Object iconMissing,iconRelative,iconBadSize,iconTooBig,iconBadOptions | ConvertTo-Json -Compress)) }
            if ($revealOk) { Write-Pass 'native-m7 host.shell.reveal returns false for missing and rejects bad paths/types' }
            else { Write-Fail 'native-m7 reveal' (($d | Select-Object revealMissing,revealRelative,revealUnc,revealUrl,revealBadType | ConvertTo-Json -Compress)) }
            if ($stateOk) { Write-Pass 'native-m7 manifest minSize/icon/backgroundColor accepted; initial size clamped to minSize; window shown after first frame' }
            else { Write-Fail 'native-m7 window state' (($d | Select-Object state,fatal | ConvertTo-Json -Compress)) }
            $hostLog = Join-Path (Join-Path $pathsRoot 'native-m7-shell') 'logs\host.log'
            $logText = if (Test-Path -LiteralPath $hostLog) { Get-Content -LiteralPath $hostLog -Raw -Encoding utf8 } else { '' }
            $logOk = ($logText -match 'host window created id=1 size=360x240') -and
                ($logText -match '\[window\] show id=1 source=frame') -and
                ($logText -match 'AppUserModelId=native-m7-shell hr=0x0*0') -and
                ($logText -notmatch 'window icon decode failed') -and
                ($logText -notmatch 'window icon load failed')
            if ($logOk) { Write-Pass 'native-m7 window options applied (clamped size, icon decoded, deferred frame show, AppUserModelId)' }
            else { Write-Fail 'native-m7 host log' ($logText.Substring([Math]::Max(0, $logText.Length - 700))) }
            if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m7 shell fixture exits cleanly' }
            else { Write-Fail 'native-m7 shell exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
        }

        # 2) clipboard/shell capabilities are opt-in on local and raw broker paths
        $denyDir = Join-Path $root 'examples\app_host\tests\native-m7-shell-deny'
        $runDir2 = New-RunDir 'native-m7-shell-deny'
        $pathsRoot2 = Join-Path $runDir2 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot2 | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot2 /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot2
        } $saved
        $report2 = Join-Path $runDir2 'report.jsonl'
        $proc = Start-NativeFixtureProcess $denyDir $report2 (Join-Path $runDir2 'out.txt') (Join-Path $runDir2 'err.txt')
        $exited2 = Wait-ProcessExit $proc 8
        $lines2 = @(Read-JsonLines $report2)
        $deny = $lines2 | Where-Object { $_.tag -eq 'm7-shell-deny' } | Select-Object -First 1
        $okDeny = [bool]$deny -and
            ($deny.data.clipLocal -eq 'E_CAPABILITY') -and
            ($deny.data.clipRaw -eq 'E_CAPABILITY') -and
            ($deny.data.revealLocal -eq 'E_CAPABILITY') -and
            ($deny.data.revealRaw -eq 'E_CAPABILITY') -and
            ($deny.data.iconLocal -eq 'E_CAPABILITY') -and
            ($deny.data.iconRaw -eq 'E_CAPABILITY')
        if ($okDeny) { Write-Pass 'native-m7 clipboard/shell capabilities are denied on local and raw broker paths' }
        else { Write-Fail 'native-m7 shell deny' ($deny | ConvertTo-Json -Depth 5 -Compress) }
        if ($exited2 -and $proc.ExitCode -eq 0) { Write-Pass 'native-m7 shell-deny fixture exits cleanly' }
        else { Write-Fail 'native-m7 shell-deny exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 3) first-frame timeout fallback still reveals a window
        $hangDir = Join-Path $runDir 'hang-app'
        New-Item -ItemType Directory -Force -Path $hangDir | Out-Null
        $hangManifest = @{
            id = 'native-m7-window-timeout'
            name = 'Native M7 Window Timeout'
            version = '1.0.0'
            apiVersion = 1
            window = @{ entry = 'missing.html'; title = 'Timeout'; size = @(320, 220) }
            capabilities = @{ app = $true }
        } | ConvertTo-Json -Depth 8
        [IO.File]::WriteAllText((Join-Path $hangDir 'app.manifest.json'), $hangManifest, [Text.UTF8Encoding]::new($false))
        $hangPaths = Join-Path $runDir 'hang-paths'
        New-Item -ItemType Directory -Force -Path $hangPaths | Out-Null
        if ($script:lowIntegrity) { & $icacls $hangPaths /setintegritylevel '(OI)(CI)Low' | Out-Null }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $hangPaths
            AGAVE_HOST_TEST_REPORT = (Join-Path $runDir 'hang-report.jsonl')
        } $saved
        $proc = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $hangDir) -WorkingDirectory $root `
            -PassThru -RedirectStandardOutput (Join-Path $runDir 'hang-out.txt') -RedirectStandardError (Join-Path $runDir 'hang-err.txt')
        $hangLog = Join-Path (Join-Path $hangPaths 'native-m7-window-timeout') 'logs\host.log'
        $hangShown = $false
        $deadline = (Get-Date).AddSeconds(6)
        while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
            if (Test-Path -LiteralPath $hangLog) {
                $t = Get-Content -LiteralPath $hangLog -Raw -Encoding utf8 -ErrorAction SilentlyContinue
                if ($t -match '\[window\] show id=1 source=timeout') { $hangShown = $true; break }
            }
            Start-Sleep -Milliseconds 120
        }
        Stop-TestProcess $proc
        $hangText = if (Test-Path -LiteralPath $hangLog) { Get-Content -LiteralPath $hangLog -Raw -Encoding utf8 } else { '' }
        if ($hangShown -and ($hangText -match 'warn first frame timeout id=1 after 1500ms')) {
            Write-Pass 'native-m7 window show falls back to timeout when first frame never arrives'
        } else {
            Write-Fail 'native-m7 window timeout fallback' ("shown={0} tail={1}" -f $hangShown, $hangText.Substring([Math]::Max(0, $hangText.Length - 500)))
        }

        # 4) invalid window manifest options are rejected explicitly
        $badCases = @(
            @{ name = 'minSize'; manifest = @{ id = 'bad-win-minsize'; apiVersion = 1; window = @{ entry = 'index.html'; minSize = @(10, 200) } }; expect = 'window.minSize' },
            @{ name = 'icon'; manifest = @{ id = 'bad-win-icon'; apiVersion = 1; window = @{ entry = 'index.html'; icon = 'icon.gif' } }; expect = 'window.icon must be a .png or .ico file' },
            @{ name = 'backgroundColor'; manifest = @{ id = 'bad-win-bg'; apiVersion = 1; window = @{ entry = 'index.html'; backgroundColor = '#12345' } }; expect = 'window.backgroundColor must be #RRGGBB' }
        )
        Set-TestEnv @{ AGAVE_APP_NO_DIALOG = '1'; AGAVE_HOST_TEST_API = $null; AGAVE_HOST_TEST_REPORT = $null; AGAVE_HOST_PATHS_ROOT = $null } $saved
        foreach ($bc in $badCases) {
            $bd = Join-Path $runDir ("bad-" + $bc.name)
            New-Item -ItemType Directory -Force -Path $bd | Out-Null
            [IO.File]::WriteAllText((Join-Path $bd 'app.manifest.json'), ($bc.manifest | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
            [IO.File]::WriteAllText((Join-Path $bd 'index.html'), '<!doctype html><html></html>', [Text.UTF8Encoding]::new($false))
            $bout = Join-Path $runDir ("bad-" + $bc.name + '-out.txt')
            $berr = Join-Path $runDir ("bad-" + $bc.name + '-err.txt')
            $bp = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $bd) -WorkingDirectory $root -PassThru -RedirectStandardOutput $bout -RedirectStandardError $berr
            $bx = Wait-ProcessExit $bp 8
            $berrText = if (Test-Path -LiteralPath $berr) { Get-Content -LiteralPath $berr -Raw -Encoding utf8 } else { '' }
            if ($bx -and $bp.ExitCode -ne 0 -and $berrText -match [regex]::Escape($bc.expect)) {
                Write-Pass ("native-m7 invalid manifest window." + $bc.name + " rejected")
            } else {
                Write-Fail ("native-m7 invalid manifest window." + $bc.name) ("exited={0} code={1} err={2}" -f $bx, $bp.ExitCode, ($berrText -replace "`r?`n", ' | '))
                Stop-TestProcess $bp
            }
        }
    } finally {
        Stop-TestProcess $proc
        if ($clipboardSaved) {
            try { Set-Clipboard -Value $(if ($null -eq $savedClipboard) { '' } else { $savedClipboard }) -ErrorAction SilentlyContinue } catch {}
        }
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM11WindowFrameTest {
    if (-not ('AgaveWinFrame' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class AgaveWinFrame {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lParam);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr hWnd, StringBuilder sb, int max);
  [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr hWnd, int nIndex);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT rect);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam, uint fuFlags, uint uTimeout, out IntPtr lpdwResult);
  public static IntPtr FindWindowByTitle(int processId, string title) {
    IntPtr found = IntPtr.Zero;
    EnumWindows(delegate(IntPtr h, IntPtr l) {
      uint wp;
      GetWindowThreadProcessId(h, out wp);
      if ((int)wp == processId) {
        StringBuilder sb = new StringBuilder(256);
        GetWindowText(h, sb, 256);
        if (sb.ToString() == title) { found = h; return false; }
      }
      return true;
    }, IntPtr.Zero);
    return found;
  }
}
'@
    }

    function Get-WindowMetrics([int]$processId, [string]$title) {
        $hwnd = [IntPtr]::Zero
        for ($i = 0; $i -lt 40 -and $hwnd -eq [IntPtr]::Zero; ++$i) {
            $hwnd = [AgaveWinFrame]::FindWindowByTitle($processId, $title)
            if ($hwnd -eq [IntPtr]::Zero) { Start-Sleep -Milliseconds 100 }
        }
        $style = 0; $cw = 0; $ch = 0; $ww = 0; $wh = 0
        if ($hwnd -ne [IntPtr]::Zero) {
            $style = [AgaveWinFrame]::GetWindowLong($hwnd, -16)
            $cr = New-Object AgaveWinFrame+RECT
            $wr = New-Object AgaveWinFrame+RECT
            [void][AgaveWinFrame]::GetClientRect($hwnd, [ref]$cr)
            [void][AgaveWinFrame]::GetWindowRect($hwnd, [ref]$wr)
            $cw = $cr.Right - $cr.Left; $ch = $cr.Bottom - $cr.Top
            $ww = $wr.Right - $wr.Left; $wh = $wr.Bottom - $wr.Top
        }
        return @{ hwnd = $hwnd; style = $style; cw = $cw; ch = $ch; ww = $ww; wh = $wh }
    }

    function Wait-Tags([string]$reportPath, [string[]]$tags, [int]$seconds) {
        $deadline = (Get-Date).AddSeconds($seconds)
        while ((Get-Date) -lt $deadline) {
            $cur = @(Read-JsonLines $reportPath)
            $missing = $false
            foreach ($t in $tags) {
                if (-not ($cur | Where-Object { $_.tag -eq $t } | Select-Object -First 1)) { $missing = $true; break }
            }
            if (-not $missing) { return $cur }
            Start-Sleep -Milliseconds 120
        }
        return @(Read-JsonLines $reportPath)
    }

    function Pick-Line($lines, [string]$tag) {
        return ($lines | Where-Object { $_.tag -eq $tag } | Select-Object -First 1)
    }

    $saved = @{}
    $proc = $null
    $runDir = $null
    try {
        # 1) manifest window.frame=system; child window.open frame=custom override
        $runDir = New-RunDir 'native-m11-window-system'
        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess (Join-Path $root 'examples\app_host\tests\native-m11-window-system') $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $lines = @(Wait-Tags $report @('m11-main-view', 'm11-handle', 'm11-bad-options', 'm11-child-custom') 8)
        $mainView = Pick-Line $lines 'm11-main-view'
        $handle = Pick-Line $lines 'm11-handle'
        $badOpts = Pick-Line $lines 'm11-bad-options'
        $childView = Pick-Line $lines 'm11-child-custom'

        $okMain = [bool]$mainView -and ($mainView.data.frame -eq 'system') -and
            ($mainView.data.descriptorWritable -eq $false) -and
            ($mainView.data.frameAfterAssign -eq 'system')
        if ($okMain) { Write-Pass 'native-m11 system view reports read-only frame=system' }
        else { Write-Fail 'native-m11 system view frame' ($mainView | ConvertTo-Json -Depth 5 -Compress) }

        $okHandle = [bool]$handle -and ($handle.data.realm -eq 'app') -and
            ($handle.data.currentIsNull -eq $true) -and
            ($handle.data.handle.frame -eq 'custom') -and
            ($handle.data.handle.descriptorWritable -eq $false)
        if ($okHandle) { Write-Pass 'native-m11 window.open({frame:custom}) handle reports read-only frame=custom' }
        else { Write-Fail 'native-m11 window.open frame override handle' ($handle | ConvertTo-Json -Depth 5 -Compress) }

        $okChild = [bool]$childView -and ($childView.data.realm -eq 'view') -and
            ($childView.data.frame -eq 'custom') -and ($childView.data.descriptorWritable -eq $false)
        if ($okChild) { Write-Pass 'native-m11 child page inherits custom frame from window.open override' }
        else { Write-Fail 'native-m11 child view frame' ($childView | ConvertTo-Json -Depth 5 -Compress) }

        $okBad = [bool]$badOpts -and ($badOpts.data.frame -eq 'E_BAD_ARG') -and
            ($badOpts.data.resizable -eq 'E_BAD_ARG')
        if ($okBad) { Write-Pass 'native-m11 invalid window.open frame/constraint options return E_BAD_ARG' }
        else { Write-Fail 'native-m11 invalid window.open options' ($badOpts | ConvertTo-Json -Depth 5 -Compress) }

        $m = Get-WindowMetrics $proc.Id 'M11 System'
        $captionMask = 0x00C00000
        $styleOk = ($m.hwnd -ne [IntPtr]::Zero) -and
            (($m.style -band $captionMask) -eq $captionMask) -and
            (($m.style -band 0x00040000) -ne 0) -and
            (($m.style -band 0x00020000) -ne 0) -and
            (($m.style -band 0x00010000) -ne 0) -and
            (($m.style -band 0x00080000) -ne 0) -and
            (($m.wh - $m.ch) -gt 20) -and (($m.ww - $m.cw) -gt 5)
        if ($styleOk) { Write-Pass 'native-m11 system window has caption/thickframe/min/max/sysmenu and native non-client area' ("style=0x{0:X8} window={1}x{2} client={3}x{4}" -f $m.style, $m.ww, $m.wh, $m.cw, $m.ch) }
        else { Write-Fail 'native-m11 system window style/geometry' ("hwnd={0} style=0x{1:X8} window={2}x{3} client={4}x{5}" -f $m.hwnd, $m.style, $m.ww, $m.wh, $m.cw, $m.ch) }

        $msgRes = [IntPtr]::Zero
        $sentClose = $false
        if ($m.hwnd -ne [IntPtr]::Zero) {
            $sentClose = ([AgaveWinFrame]::SendMessageTimeout($m.hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero, 2, 3000, [ref]$msgRes) -ne [IntPtr]::Zero)
        }
        $closingLine = $null
        $closeDeadline = (Get-Date).AddSeconds(2)
        while ((Get-Date) -lt $closeDeadline) {
            $closingLine = @(Read-JsonLines $report) | Where-Object { $_.tag -eq 'm11-system-closing' } | Select-Object -First 1
            if ($closingLine) { break }
            Start-Sleep -Milliseconds 80
        }
        if ($sentClose -and [bool]$closingLine -and ($closingLine.data.prevented -eq $true)) {
            Write-Pass 'native-m11 system window WM_CLOSE enters closing handshake (preventDefault keeps window)'
        } else {
            Write-Fail 'native-m11 system WM_CLOSE closing handshake' ("sent={0} closing={1}" -f $sentClose, ($closingLine | ConvertTo-Json -Depth 4 -Compress))
        }

        $exited = Wait-ProcessExit $proc 14
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m11 system fixture exits cleanly' }
        else { Write-Fail 'native-m11 system fixture exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 2) constrained system window: buttons/styles disabled, API calls rejected, quit works
        $runDir = New-RunDir 'native-m11-window-constrained'
        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess (Join-Path $root 'examples\app_host\tests\native-m11-window-constrained') $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $lines = @(Wait-Tags $report @('m11-constrained') 8)
        $con = Pick-Line $lines 'm11-constrained'
        $cd = if ($con) { $con.data } else { $null }
        $okCon = [bool]$cd -and ($cd.frame -eq 'system') -and
            ($cd.minimizeCode -eq 'E_CAPABILITY') -and ($cd.maximizeCode -eq 'E_CAPABILITY') -and
            ($cd.closeCode -eq 'E_CAPABILITY') -and ($cd.restoreCode -eq 'resolved') -and
            ($cd.stateBefore.minimized -eq $false) -and ($cd.stateBefore.maximized -eq $false) -and
            ($cd.stateAfter.minimized -eq $false) -and ($cd.stateAfter.maximized -eq $false) -and
            ($cd.stateAfter.closed -eq $false)
        if ($okCon) { Write-Pass 'native-m11 constraints reject minimize/maximize/close with E_CAPABILITY while restore works' }
        else { Write-Fail 'native-m11 constrained API checks' ($con | ConvertTo-Json -Depth 6 -Compress) }

        $m = Get-WindowMetrics $proc.Id 'M11 Constrained'
        $styleConOk = ($m.hwnd -ne [IntPtr]::Zero) -and
            (($m.style -band $captionMask) -eq $captionMask) -and
            (($m.style -band 0x00040000) -eq 0) -and
            (($m.style -band 0x00020000) -eq 0) -and
            (($m.style -band 0x00010000) -eq 0) -and
            (($m.style -band 0x00080000) -eq 0) -and
            (($m.wh - $m.ch) -gt 20)
        if ($styleConOk) { Write-Pass 'native-m11 constrained system window hides thickframe/min/max/close style bits' ("style=0x{0:X8} window={1}x{2} client={3}x{4}" -f $m.style, $m.ww, $m.wh, $m.cw, $m.ch) }
        else { Write-Fail 'native-m11 constrained window style/geometry' ("hwnd={0} style=0x{1:X8} window={2}x{3} client={4}x{5}" -f $m.hwnd, $m.style, $m.ww, $m.wh, $m.cw, $m.ch) }

        $msgRes2 = [IntPtr]::Zero
        if ($m.hwnd -ne [IntPtr]::Zero) {
            [void][AgaveWinFrame]::SendMessageTimeout($m.hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero, 2, 3000, [ref]$msgRes2)
        }
        Start-Sleep -Milliseconds 300
        if (-not $proc.HasExited) { Write-Pass 'native-m11 closable:false ignores WM_CLOSE while running' }
        else { Write-Fail 'native-m11 closable:false WM_CLOSE guard' "process exited after WM_CLOSE code=$($proc.ExitCode)" }

        $exited = Wait-ProcessExit $proc 14
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m11 closable:false still quits cleanly via host.app.quit' }
        else { Write-Fail 'native-m11 constrained fixture exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 3) explicit frame=custom keeps frameless client geometry
        $runDir = New-RunDir 'native-m11-window-custom'
        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess (Join-Path $root 'examples\app_host\tests\native-m11-window-custom') $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt')
        $lines = @(Wait-Tags $report @('m11-custom-view') 8)
        $cv = Pick-Line $lines 'm11-custom-view'
        $okCv = [bool]$cv -and ($cv.data.realm -eq 'view') -and
            ($cv.data.frame -eq 'custom') -and ($cv.data.descriptorWritable -eq $false)
        if ($okCv) { Write-Pass 'native-m11 explicit frame=custom view reports read-only frame=custom' }
        else { Write-Fail 'native-m11 custom view frame' ($cv | ConvertTo-Json -Depth 5 -Compress) }

        $m = Get-WindowMetrics $proc.Id 'M11 Custom'
        $customGeomOk = ($m.hwnd -ne [IntPtr]::Zero) -and
            ([Math]::Abs($m.ww - $m.cw) -le 4) -and ([Math]::Abs($m.wh - $m.ch) -le 4)
        if ($customGeomOk) { Write-Pass 'native-m11 custom window keeps frameless client rect' ("window={0}x{1} client={2}x{3}" -f $m.ww, $m.wh, $m.cw, $m.ch) }
        else { Write-Fail 'native-m11 custom window geometry' ("hwnd={0} style=0x{1:X8} window={2}x{3} client={4}x{5}" -f $m.hwnd, $m.style, $m.ww, $m.wh, $m.cw, $m.ch) }

        $exited = Wait-ProcessExit $proc 12
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m11 custom fixture exits cleanly' }
        else { Write-Fail 'native-m11 custom fixture exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }

        # 4) invalid window.frame / constraint manifest values rejected explicitly
        $badCases = @(
            @{ name = 'frame'; manifest = @{ id = 'bad-win-frame'; apiVersion = 1; window = @{ entry = 'index.html'; frame = 'native' } }; expect = 'window.frame must be "custom" or "system"' },
            @{ name = 'resizable'; manifest = @{ id = 'bad-win-resizable'; apiVersion = 1; window = @{ entry = 'index.html'; resizable = 'yes' } }; expect = 'window.resizable must be a boolean' }
        )
        Set-TestEnv @{ AGAVE_APP_NO_DIALOG = '1'; AGAVE_HOST_TEST_API = $null; AGAVE_HOST_TEST_REPORT = $null; AGAVE_HOST_PATHS_ROOT = $null } $saved
        foreach ($bc in $badCases) {
            $bd = Join-Path $runDir ("bad-" + $bc.name)
            New-Item -ItemType Directory -Force -Path $bd | Out-Null
            [IO.File]::WriteAllText((Join-Path $bd 'app.manifest.json'), ($bc.manifest | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
            [IO.File]::WriteAllText((Join-Path $bd 'index.html'), '<!doctype html><html></html>', [Text.UTF8Encoding]::new($false))
            $bout = Join-Path $runDir ("bad-" + $bc.name + '-out.txt')
            $berr = Join-Path $runDir ("bad-" + $bc.name + '-err.txt')
            $bp = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $bd) -WorkingDirectory $root -PassThru -RedirectStandardOutput $bout -RedirectStandardError $berr
            $bx = Wait-ProcessExit $bp 8
            $berrText = if (Test-Path -LiteralPath $berr) { Get-Content -LiteralPath $berr -Raw -Encoding utf8 } else { '' }
            if ($bx -and $bp.ExitCode -ne 0 -and $berrText -match [regex]::Escape($bc.expect)) {
                Write-Pass ("native-m11 invalid manifest window." + $bc.name + " rejected")
            } else {
                Write-Fail ("native-m11 invalid manifest window." + $bc.name) ("exited={0} code={1} err={2}" -f $bx, $bp.ExitCode, ($berrText -replace "`r?`n", ' | '))
                Stop-TestProcess $bp
            }
        }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-FileManagerNativeTest {
    $appDir = Join-Path $root 'examples\app_host\file-manager'
    $runDir = New-RunDir 'file-manager-native'
    $pathsRoot = Join-Path $runDir 'paths'
    $dlgDir = Join-Path $runDir 'dlg'
    $fixture = Join-Path $dlgDir 'picked'
    $saved = @{}
    $proc = $null
    try {
        New-Item -ItemType Directory -Force -Path (Join-Path $fixture 'docs\build\deep'), (Join-Path $fixture 'media'), $pathsRoot | Out-Null
        $utf8NoBom = [Text.UTF8Encoding]::new($false)
        [IO.File]::WriteAllText((Join-Path $fixture 'docs\build\deep\deep.txt'), 'deep', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $fixture 'docs\readme.md'), '# readme', $utf8NoBom)
        [IO.File]::WriteAllBytes((Join-Path $fixture 'media\logo.bin'), (New-Object byte[] 1024))
        [IO.File]::WriteAllText((Join-Path $fixture 'notes.txt'), 'notes', $utf8NoBom)
        [IO.File]::WriteAllText((Join-Path $fixture 'zeta.txt'), 'zeta', $utf8NoBom)
        if ($script:lowIntegrity) {
            & $icacls $dlgDir /setintegritylevel '(OI)(CI)Low' | Out-Null
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
            AGAVE_HOST_TEST_DIALOG = $dlgDir
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $appDir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt') @('--selftest')
        $exited = Wait-ProcessExit $proc 20
        $lines = @(Read-JsonLines $report)
        $res = $lines | Where-Object { $_.tag -eq 'file-manager-native' } | Select-Object -First 1
        if (-not $res) {
            Write-Fail 'file-manager native selftest report' ("missing report; lines={0} exited={1} code={2}" -f $lines.Count, $proc.HasExited, $proc.ExitCode)
        } else {
            $d = $res.data
            $checks = @($d.checks)
            $failedChecks = @($checks | Where-Object { $_.ok -ne $true })
            $ok = ($d.ok -eq $true) -and ($d.total -ge 15) -and ($d.passed -eq $d.total) -and ($failedChecks.Count -eq 0) -and
                ($d.rootName -eq 'picked') -and ($checks.Count -ge 15)
            if ($ok) { Write-Pass 'file-manager native entry selftest (host.dialog + host.fs + host.window, no preload/main)' "checks=$($d.passed)/$($d.total)" }
            else { Write-Fail 'file-manager native selftest' ("ok={0} passed={1} total={2} root={3} failed={4}" -f $d.ok, $d.passed, $d.total, $d.rootName, (($failedChecks | Select-Object -First 3 | ConvertTo-Json -Depth 5 -Compress) -join ';')) }
            $diskOk = (Test-Path -LiteralPath (Join-Path $fixture 'docs\readme.md')) -and
                (Test-Path -LiteralPath (Join-Path $fixture 'notes.txt')) -and
                (Test-Path -LiteralPath (Join-Path $fixture 'media\logo.bin')) -and
                (Test-Path -LiteralPath (Join-Path $fixture 'media\renamed.txt')) -and
                (-not (Test-Path -LiteralPath (Join-Path $fixture 'created-by-selftest'))) -and
                (-not (Test-Path -LiteralPath (Join-Path $fixture 'archive-selftest')))
            if ($diskOk) { Write-Pass 'file-manager native selftest disk state after mkdir/rename/copy/move/remove' }
            else { Write-Fail 'file-manager native disk state' ("exists: notes={0} mediaRenamed={1} created={2} archive={3}" -f (Test-Path -LiteralPath (Join-Path $fixture 'notes.txt')), (Test-Path -LiteralPath (Join-Path $fixture 'media\renamed.txt')), (Test-Path -LiteralPath (Join-Path $fixture 'created-by-selftest')), (Test-Path -LiteralPath (Join-Path $fixture 'archive-selftest'))) }
            $hostLog = Join-Path $pathsRoot 'file-manager\logs\host.log'
            $logText = if (Test-Path -LiteralPath $hostLog) { Get-Content -LiteralPath $hostLog -Raw -Encoding utf8 } else { '' }
            if ($logText -match 'native app has no main\.js \(view-only\)') {
                Write-Pass 'file-manager native entry runs view-only without main/preload'
            } else {
                Write-Fail 'file-manager native view-only log' ("logExists={0}" -f (Test-Path -LiteralPath $hostLog))
            }
            $lastRoot = Join-Path $pathsRoot 'file-manager\data\last-root.txt'
            if (Test-Path -LiteralPath $lastRoot) { Write-Pass 'file-manager native entry uses host.paths data root' }
            else { Write-Fail 'file-manager native data root' 'last-root.txt not written' }
        }
        if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'file-manager native fixture exits cleanly' }
        else { Write-Fail 'file-manager native exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM12FsProductTest {
    $saved = @{}
    $proc = $null
    $savedClipboard = $null
    $clipboardSaved = $false
    try {
        $dir = Join-Path $root 'examples\app_host\tests\native-m12-fs-product'
        $runDir = New-RunDir 'native-m12-fs-product'
        $workRoot = Join-Path $runDir 'work-root'
        New-Item -ItemType Directory -Force -Path $workRoot | Out-Null
        New-Item -ItemType Directory -Force -Path (Join-Path $workRoot 'sub') | Out-Null
        $filePath = Join-Path $workRoot 'a.txt'
        [IO.File]::WriteAllText($filePath, 'alpha', [Text.UTF8Encoding]::new($false))
        $missingDir = Join-Path $runDir 'does-not-exist'

        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        try { $savedClipboard = Get-Clipboard -Raw -ErrorAction Stop; $clipboardSaved = $true } catch { $clipboardSaved = $false }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt') @(
            "--root=$workRoot", "--file=$filePath", "--missing=$missingDir")
        $exited = Wait-ProcessExit $proc 12
        $lines = @(Read-JsonLines $report)
        $res = $lines | Where-Object { $_.tag -eq 'm12-fs-product' } | Select-Object -First 1
        if (-not $res) {
            Write-Fail 'native-m12-fs-product report' "missing report (exited=$($proc.HasExited) code=$($proc.ExitCode))"
        } else {
            $d = $res.data
            $rootOk = ($d.rootKind -eq 'directory') -and ($d.rootPath -ieq $workRoot) -and ($d.rootReadOnly -eq $false)
            $statOk = $d.st.kind -eq 'file' -and $d.st.createdAt -and $d.st.accessedAt -and
                $d.st.readonly -and $d.st.hidden -and $d.st.system -and $d.st.reparse
            $listOk = $d.list.hasA -and $d.list.createdAt -and $d.list.readonly -and
                $d.list.hidden -and $d.list.system -and $d.list.reparse
            $volOk = $d.volumes.isArray -and ($d.volumes.count -ge 1) -and $d.volumes.hasReadyFixed
            $knownOk = $d.known.isArray -and ($d.known.count -ge 3) -and $d.known.hasHome -and $d.known.shapeOk
            $errOk = ($d.notFoundStat -eq 'E_NOT_FOUND') -and ($d.notFoundRemove -eq 'E_NOT_FOUND') -and
                ($d.conflictMkdir -eq 'E_CONFLICT') -and ($d.openRootFile -eq 'E_BAD_ARG') -and
                ($d.openRootRelative -eq 'E_BAD_ARG') -and ($d.openRootMissing -eq 'E_NOT_FOUND') -and
                ($d.trashRoot -eq 'E_BAD_ARG') -and ($d.trashDotDot -eq 'E_CAPABILITY') -and
                ($d.trashMissing -eq 'E_NOT_FOUND')
            $shellOk = ($d.openMissing -eq $false) -and ($d.openRelative -eq 'E_BAD_ARG') -and
                ($d.openUrl -eq 'E_BAD_ARG') -and ($d.openBadType -eq 'E_BAD_ARG')
            $clipOk = ($d.clipWriteText -eq $true) -and ($d.clipReadText -eq 'm12-clip-text') -and
                ($d.clipWriteFiles -eq $true) -and $d.clipFilesHas -and
                ($d.clipWriteBad -eq 'E_BAD_ARG') -and ($d.clipWriteRelative -eq 'E_BAD_ARG') -and
                ($d.clipWriteEmpty -eq 'E_BAD_ARG')
            if ($rootOk) { Write-Pass 'native-m12 fs.openRoot opens local directory root' }
            else { Write-Fail 'native-m12 fs.openRoot' (($d | Select-Object rootKind,rootPath,rootReadOnly,fatal | ConvertTo-Json -Compress)) }
            if ($statOk -and $listOk) { Write-Pass 'native-m12 fs.stat/list expose createdMs/accessedMs/readonly/hidden/system/reparse' }
            else { Write-Fail 'native-m12 stat/list fields' (($d | Select-Object st,list,fatal | ConvertTo-Json -Depth 5 -Compress)) }
            if ($volOk) { Write-Pass 'native-m12 fs.volumes lists ready fixed volumes with capacity fields' }
            else { Write-Fail 'native-m12 fs.volumes' (($d | Select-Object volumes,fatal | ConvertTo-Json -Depth 5 -Compress)) }
            if ($knownOk) { Write-Pass 'native-m12 fs.knownRoots lists home/known folders with name/path' }
            else { Write-Fail 'native-m12 fs.knownRoots' (($d | Select-Object known,fatal | ConvertTo-Json -Depth 5 -Compress)) }
            if ($errOk) { Write-Pass 'native-m12 structured fs error codes (NOT_FOUND/CONFLICT) and openRoot/trash guards' }
            else { Write-Fail 'native-m12 fs errors' (($d | Select-Object notFoundStat,notFoundRemove,conflictMkdir,openRootFile,openRootRelative,openRootMissing,trashRoot,trashDotDot,trashMissing,fatal | ConvertTo-Json -Compress)) }
            if ($shellOk) { Write-Pass 'native-m12 shell.openPath missing->false and validates local absolute path' }
            else { Write-Fail 'native-m12 shell.openPath' (($d | Select-Object openMissing,openRelative,openUrl,openBadType,fatal | ConvertTo-Json -Compress)) }
            if ($clipOk) { Write-Pass 'native-m12 clipboard readText/writeFiles/readFiles roundtrip and guards' }
            else { Write-Fail 'native-m12 clipboard' (($d | Select-Object clipWriteText,clipReadText,clipWriteFiles,clipFilesHas,clipWriteBad,clipWriteRelative,clipWriteEmpty,fatal | ConvertTo-Json -Compress)) }
            if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m12 fs-product fixture exits cleanly' }
            else { Write-Fail 'native-m12 fs-product exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
        }

        $denyDir = Join-Path $root 'examples\app_host\tests\native-m12-deny'
        $runDir2 = New-RunDir 'native-m12-deny'
        $pathsRoot2 = Join-Path $runDir2 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot2 | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot2 /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot2
        } $saved
        $report2 = Join-Path $runDir2 'report.jsonl'
        $proc = Start-NativeFixtureProcess $denyDir $report2 (Join-Path $runDir2 'out.txt') (Join-Path $runDir2 'err.txt')
        $exited2 = Wait-ProcessExit $proc 8
        $lines2 = @(Read-JsonLines $report2)
        $deny = $lines2 | Where-Object { $_.tag -eq 'm12-deny' } | Select-Object -First 1
        $okDeny = [bool]$deny -and
            ($deny.data.volumes -eq 'E_CAPABILITY') -and ($deny.data.known -eq 'E_CAPABILITY') -and
            ($deny.data.openRoot -eq 'E_CAPABILITY') -and ($deny.data.trash -eq 'E_CAPABILITY') -and
            ($deny.data.openPath -eq 'E_CAPABILITY') -and ($deny.data.clipReadText -eq 'E_CAPABILITY') -and
            ($deny.data.clipReadFiles -eq 'E_CAPABILITY') -and ($deny.data.clipWriteFiles -eq 'E_CAPABILITY') -and
            ($deny.data.rawVolumes -eq 'E_CAPABILITY') -and ($deny.data.rawOpenPath -eq 'E_CAPABILITY') -and
            ($deny.data.rawClipFiles -eq 'E_CAPABILITY')
        if ($okDeny) { Write-Pass 'native-m12 new fs/shell/clipboard caps denied on local and raw broker paths' }
        else { Write-Fail 'native-m12 deny' ($deny | ConvertTo-Json -Depth 5 -Compress) }
        if ($exited2 -and $proc.ExitCode -eq 0) { Write-Pass 'native-m12 deny fixture exits cleanly' }
        else { Write-Fail 'native-m12 deny exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
    } finally {
        Stop-TestProcess $proc
        if ($clipboardSaved) {
            try { Set-Clipboard -Value $(if ($null -eq $savedClipboard) { '' } else { $savedClipboard }) -ErrorAction SilentlyContinue } catch {}
        }
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM14CrossRootTest {
    $saved = @{}
    $proc = $null
    try {
        $dir = Join-Path $root 'examples\app_host\tests\native-m14-cross-root'
        $runDir = New-RunDir 'native-m14-cross-root'
        $rootA = Join-Path $runDir 'root-a'
        $rootB = Join-Path $runDir 'root-b'
        New-Item -ItemType Directory -Force -Path (Join-Path $rootA 'tree\sub') | Out-Null
        New-Item -ItemType Directory -Force -Path (Join-Path $rootA 'cancel-src') | Out-Null
        New-Item -ItemType Directory -Force -Path $rootB | Out-Null
        [IO.File]::WriteAllText((Join-Path $rootA 'src.txt'), 'alpha')
        [IO.File]::WriteAllText((Join-Path $rootA 'move-me.txt'), 'move')
        [IO.File]::WriteAllText((Join-Path $rootA 'tree\top.txt'), 'top')
        [IO.File]::WriteAllText((Join-Path $rootA 'tree\sub\nested.txt'), 'nested-content')
        $small = New-Object byte[] 512
        for ($i = 0; $i -lt 600; ++$i) {
            [IO.File]::WriteAllBytes((Join-Path $rootA ("cancel-src\f{0:D4}.bin" -f $i)), $small)
        }

        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt') @("--root-a=$rootA", "--root-b=$rootB")
        $exited = Wait-ProcessExit $proc 20
        $lines = @(Read-JsonLines $report)
        $res = $lines | Where-Object { $_.tag -eq 'm14-cross-root' } | Select-Object -First 1
        if (-not $res) {
            Write-Fail 'native-m14-cross-root report' "missing report (exited=$($proc.HasExited) code=$($proc.ExitCode))"
        } else {
            $d = $res.data
            $fileOk = $d.fileCopy.kind -eq 'file' -and $d.fileCopy.size -eq 5 -and $d.fileCopy.content -eq 'alpha'
            $treeOk = $d.treeCopy.kind -eq 'directory' -and $d.treeCopy.top -eq 'top' -and $d.treeCopy.nested -eq 'nested-content'
            $guardOk = $d.conflict -eq 'E_CONFLICT' -and $d.escapeSrc -eq 'E_CAPABILITY' -and
                $d.escapeDst -eq 'E_CAPABILITY' -and $d.badDstHandle -eq 'E_HANDLE_CLOSED' -and
                $d.intoItself -eq 'E_CAPABILITY'
            $moveOk = $d.move.kind -eq 'file' -and $d.move.content -eq 'move' -and $d.move.sourceGone
            $cancelOk = $d.cancel.code -eq 'E_CANCELLED' -and $d.cancel.aborted -and
                $d.cancel.sawCopy -and $d.cancel.cleaned
            if ($fileOk) { Write-Pass 'native-m14 copyTo copies file across root handles' }
            else { Write-Fail 'native-m14 copyTo file' (($d | Select-Object fileCopy,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($treeOk) { Write-Pass 'native-m14 copyTo copies directory tree across root handles' }
            else { Write-Fail 'native-m14 copyTo tree' (($d | Select-Object treeCopy,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($guardOk) { Write-Pass 'native-m14 cross-root conflict/escape/handle/nested-root guards' }
            else { Write-Fail 'native-m14 cross-root guards' (($d | Select-Object conflict,escapeSrc,escapeDst,badDstHandle,intoItself,fatal | ConvertTo-Json -Compress)) }
            if ($moveOk) { Write-Pass 'native-m14 moveTo moves file across root handles' }
            else { Write-Fail 'native-m14 moveTo' (($d | Select-Object move,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($cancelOk) { Write-Pass 'native-m14 cross-root copy cancel returns E_CANCELLED and cleans target' }
            else { Write-Fail 'native-m14 cross-root cancel' (($d | Select-Object cancel,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m14 cross-root fixture exits cleanly' }
            else { Write-Fail 'native-m14 cross-root exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
        }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

function Invoke-NativeM13FsJobTest {
    $saved = @{}
    $proc = $null
    try {
        $dir = Join-Path $root 'examples\app_host\tests\native-m13-fs-job'
        $runDir = New-RunDir 'native-m13-fs-job'
        $workRoot = Join-Path $runDir 'work-root'
        New-Item -ItemType Directory -Force -Path $workRoot | Out-Null
        $bigBytes = New-Object byte[] (2 * 1024 * 1024)
        [IO.File]::WriteAllBytes((Join-Path $workRoot 'big.bin'), $bigBytes)
        $tree = Join-Path $workRoot 'tree'
        $sub = Join-Path $tree 'sub'
        New-Item -ItemType Directory -Force -Path $sub | Out-Null
        [IO.File]::WriteAllText((Join-Path $tree 'top.txt'), 'top')
        [IO.File]::WriteAllText((Join-Path $sub 'nested.txt'), 'nested-content')
        $cancelSrc = Join-Path $workRoot 'cancel-src'
        New-Item -ItemType Directory -Force -Path $cancelSrc | Out-Null
        $small = New-Object byte[] 512
        for ($i = 0; $i -lt 1000; ++$i) {
            [IO.File]::WriteAllBytes((Join-Path $cancelSrc ("f{0:D4}.bin" -f $i)), $small)
        }
        $removable = Join-Path $workRoot 'removable'
        $remSub = Join-Path $removable 'sub'
        New-Item -ItemType Directory -Force -Path $remSub | Out-Null
        [IO.File]::WriteAllText((Join-Path $removable 'b.txt'), 'b')
        [IO.File]::WriteAllText((Join-Path $remSub 'a.txt'), 'a')
        [IO.File]::WriteAllText((Join-Path $remSub 'c.txt'), 'c')

        $pathsRoot = Join-Path $runDir 'paths'
        New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
        if ($script:lowIntegrity) {
            & $icacls $pathsRoot /setintegritylevel '(OI)(CI)Low' | Out-Null
        }
        Set-TestEnv @{
            AGAVE_HOST_TEST_API = '1'
            AGAVE_APP_NO_DIALOG = '1'
            AGAVE_HOST_PATHS_ROOT = $pathsRoot
        } $saved
        $report = Join-Path $runDir 'report.jsonl'
        $proc = Start-NativeFixtureProcess $dir $report (Join-Path $runDir 'out.txt') (Join-Path $runDir 'err.txt') @("--root=$workRoot")
        $exited = Wait-ProcessExit $proc 15
        $lines = @(Read-JsonLines $report)
        $res = $lines | Where-Object { $_.tag -eq 'm13-fs-job' } | Select-Object -First 1
        if (-not $res) {
            Write-Fail 'native-m13-fs-job report' "missing report (exited=$($proc.HasExited) code=$($proc.ExitCode))"
        } else {
            $d = $res.data
            $fileOk = $d.file.kind -eq 'file' -and $d.file.size -eq (2 * 1024 * 1024) -and
                $d.file.sawScan -and $d.file.sawCopy -and $d.file.progressCount -ge 2 -and
                $d.file.allBytesMatch -and $d.file.lastCopy -and
                $d.file.lastCopy.bytesDone -eq (2 * 1024 * 1024) -and
                $d.file.lastCopy.bytesTotal -eq (2 * 1024 * 1024) -and $d.file.lastCopy.done -eq 1
            $treeOk = $d.tree.kind -eq 'directory' -and $d.tree.topSize -eq 3 -and
                $d.tree.nestedSize -eq 14 -and $d.tree.sawCopy -and
                $d.tree.lastDone -eq $d.tree.lastTotal -and $d.tree.lastTotal -eq 4
            $cancelOk = $d.cancel.code -eq 'E_CANCELLED' -and $d.cancel.aborted -and
                $d.cancel.cleaned -and $d.cancel.sawCopy
            $removeOk = $d.remove.ok -and $d.remove.gone -and $d.remove.sawRemove -and
                $d.remove.lastDone -eq $d.remove.lastTotal -and $d.remove.lastTotal -eq 5
            if ($fileOk) { Write-Pass 'native-m13 file copy reports scan/copy progress with final byte counts' }
            else { Write-Fail 'native-m13 file copy progress' (($d | Select-Object file,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($treeOk) { Write-Pass 'native-m13 directory copy recursive result and item totals' }
            else { Write-Fail 'native-m13 directory copy' (($d | Select-Object tree,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($cancelOk) { Write-Pass 'native-m13 AbortSignal cancels copy with E_CANCELLED and cleans partial target' }
            else { Write-Fail 'native-m13 cancel copy' (($d | Select-Object cancel,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($removeOk) { Write-Pass 'native-m13 directory remove reports progress and deletes tree' }
            else { Write-Fail 'native-m13 remove progress' (($d | Select-Object remove,fatal | ConvertTo-Json -Depth 6 -Compress)) }
            if ($d.conflictCopy -eq 'E_CONFLICT') { Write-Pass 'native-m13 copy conflict still returns E_CONFLICT' }
            else { Write-Fail 'native-m13 copy conflict' (($d | Select-Object conflictCopy,fatal | ConvertTo-Json -Compress)) }
            if ($exited -and $proc.ExitCode -eq 0) { Write-Pass 'native-m13 fs-job fixture exits cleanly' }
            else { Write-Fail 'native-m13 fs-job exit' "exited=$($proc.HasExited) code=$($proc.ExitCode)"; Stop-TestProcess $proc }
        }
    } finally {
        Stop-TestProcess $proc
        Restore-TestEnv $saved
    }
}

Write-Host "app_host API tests (exe=$exe, M0 legacy + engine gate + M1-M6b native API)"
Invoke-HostBinaryContractTest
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
        Invoke-NativeSecretsTest
        Invoke-NativeM4Test
        Invoke-NativeMainM4Test
        Invoke-NativeM5Test
        Invoke-NativeM6aTest
        Invoke-NativeM6bTest
        Invoke-NativeM7Test
        Invoke-NativeM7ShellTest
        Invoke-NativeM9AppResourceTest
        Invoke-NativeM9WindowTest
        Invoke-NativeM10WebOriginTest
        Invoke-NativeM11WindowFrameTest
        Invoke-NativeM12FsProductTest
        Invoke-NativeM13FsJobTest
        Invoke-NativeM14CrossRootTest
    }
    if ($true) {
        if (-not $SkipFileManager) { Invoke-FileManagerRegression; Invoke-FileManagerNativeTest }
        if (-not $SkipArgus) { Invoke-ArgusSmoke }
    }
}

Write-Host ("app_host API tests: {0} passed, {1} failed" -f $script:passed, $script:failed)
if ($script:failed -gt 0) { exit 1 }
Write-Host 'app_host API checks passed' -ForegroundColor Green