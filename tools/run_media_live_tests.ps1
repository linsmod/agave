# tools/run_media_live_tests.ps1
#
# Live playback regression: <video src="rtsp://..."> through the real decoder
# pipeline, using tools/rtsp_test_server.py as a repeatable local fixture.
# Covers:
#   - metadata is live (real=1, dur=0, dim=640x360, err=null), frames decode
#     (frameValid=1 in AGB_MEDIA_DEBUG), clock advances at wall-clock rate;
#   - pause freezes the clock, resume continues; currentTime and playbackRate
#     assignments are ignored (no seek / no rate restart);
#   - peer disconnect surfaces error.code=2 (MEDIA_ERR_NETWORK), ended=0,
#     keeps src;
#   - load()+play() after the error reconnects and decodes frames again.
#
# Usage:
#   pwsh -File tools/run_media_live_tests.ps1
#
# Exit code 0 when every assertion passes (skips are not failures).

$ErrorActionPreference = 'Stop'

$root   = Split-Path -Parent $PSScriptRoot
$shell  = Join-Path $root 'build-zig-native\agave_shell.exe'
$pages  = Join-Path $root 'tools\pages'
$fixture = Join-Path $pages 'fixtures\media\clip640x360.mp4'
$serverPy = Join-Path $PSScriptRoot 'rtsp_test_server.py'

if (-not (Test-Path $shell)) {
    Write-Host "missing $shell (build first: pwsh -File tools/build_project.ps1)"
    exit 1
}

if (-not (Get-Command ffmpeg.exe -ErrorAction SilentlyContinue)) {
    Write-Host 'SKIP: ffmpeg not installed (live playback needs it)'
    exit 0
}

if (-not (Get-Command python.exe -ErrorAction SilentlyContinue)) {
    Write-Host 'SKIP: python not installed (RTSP fixture server needs it)'
    exit 0
}

if (-not (Test-Path $fixture)) {
    Write-Host "missing fixture $fixture"
    exit 1
}

$failures = 0
$skips = 0

function Probe {
    param([string]$Query, [string]$Script, [int]$Wait = 300, [int]$Settle = 22000,
          [hashtable]$Env = @{ AGB_MEDIA_DEBUG = '1' })

    $saved = @{}
    foreach ($k in $Env.Keys) {
        $saved[$k] = [Environment]::GetEnvironmentVariable($k)
        Set-Item -Path "env:$k" -Value $Env[$k]
    }

    $shellArgs = @('--probe', $Query, '--wait', "$Wait", '--settle', "$Settle")
    if ($Script) { $shellArgs += @('--eval-file', $Script) }

    $output = & $shell @shellArgs 2>&1 | Out-String

    foreach ($k in $saved.Keys) {
        if ($null -eq $saved[$k]) { Remove-Item -Path "env:$k" -ErrorAction SilentlyContinue }
        else { Set-Item -Path "env:$k" -Value $saved[$k] }
    }

    $line = ($output -split "`r?`n" | Where-Object { $_ -match '\[exit\]' } | Select-Object -First 1)

    [pscustomobject]@{
        Text = $output
        Exit = if ($line) { ($line -replace '^.*\[exit\]\s*', '') } else { $null }
    }
}

function Check {
    param([string]$Name, $Actual, [scriptblock]$Test, [string]$Expect)

    if ($null -eq $Actual -or $Actual -eq '') {
        Write-Host ("  FAIL {0}: no [exit] line" -f $Name)
        $script:failures++
        return
    }

    if (& $Test $Actual) {
        Write-Host ("  ok   {0}" -f $Name)
    } else {
        Write-Host ("  FAIL {0}: expected {1}" -f $Name, $Expect)
        Write-Host ("       {0}" -f $Actual)
        $script:failures++
    }
}

function Number {
    param($Text, [string]$Pattern)
    if ($Text -match $Pattern) { return [double]$Matches[1] }
    return -1
}

function Start-Fixture {
    param([int]$Port, [double]$CloseAfter = 0)

    $argList = @($serverPy, '--fixture', $fixture, '--port', "$Port")
    if ($CloseAfter -gt 0) { $argList += @('--close-after', "$CloseAfter") }

    $proc = Start-Process -FilePath python.exe -ArgumentList $argList -PassThru -WindowStyle Hidden

    $deadline = (Get-Date).AddSeconds(5)
    do {
        Start-Sleep -Milliseconds 150
        if ($proc.HasExited) { throw "fixture server exited early on port $Port" }
        $client = New-Object System.Net.Sockets.TcpClient
        try {
            $client.Connect('127.0.0.1', $Port)
            $client.Close()
            break
        } catch {
            $client.Close()
        }
    } while ((Get-Date) -lt $deadline)

    return $proc
}

function Stop-Fixture {
    param($Proc, [int]$Port)

    if ($Proc -and -not $Proc.HasExited) {
        Stop-Process -Id $Proc.Id -Force -ErrorAction SilentlyContinue
    }

    # Decoders left over from this fixture (only this port's URL).
    Get-CimInstance Win32_Process -Filter "Name='ffmpeg.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -and $_.CommandLine.Contains("rtsp://127.0.0.1:$Port/live") } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
}

$basePort = Get-Random -Minimum 18600 -Maximum 18900

# --- 1. live playback: metadata, frames, clock, pause, ignored seek/rate -----
Write-Host '== live: metadata / frames / clock / pause / ignored seek+rate'

$port = $basePort
$server = $null
try {
    $server = Start-Fixture -Port $port
    $enc = [uri]::EscapeDataString("rtsp://127.0.0.1:$port/live")
    $run = Probe -Query "$pages\cap_media_real.html?src=$enc" -Script "$pages\cap_media_live_state.js"

    Check 'live metadata (real/dur/dim/err)' $run.Exit {
        param($t)
        $t -match 'afterPlay:.*real=true.*dur=0\.00.*dim=640x360.*err=null'
    } 'afterPlay: real=true dur=0.00 dim=640x360 err=null'
    Check 'play() returns a Promise' $run.Exit { param($t) $t -match 'promise=true' } 'promise=true'
    Check 'clock advances at wall rate' $run.Exit {
        param($t)
        $adv = Number $t 'resumed: advanced=([\d.]+) elapsed=([\d.]+)'
        $el  = Number $t 'resumed: advanced=[\d.]+ elapsed=([\d.]+)'
        ($adv -gt 1.0) -and ($el -gt 0) -and ([math]::Abs($adv - $el) -lt 0.30)
    } 'resumed advanced within 0.30 s of elapsed'
    Check 'pause freezes clock' $run.Exit { param($t) $t -match 'pauseDrift=0\.000' } 'pauseDrift=0.000'
    Check 'currentTime assignment ignored' $run.Exit {
        param($t) $t -match 'seekIgnored=1' -and $t -match 'seekEvents=1'
    } 'seekIgnored=1 seekEvents=1'
    Check 'playbackRate assignment does not speed live clock' $run.Exit {
        param($t)
        $adv = Number $t 'resumed: advanced=([\d.]+) elapsed=([\d.]+)'
        $el  = Number $t 'resumed: advanced=[\d.]+ elapsed=([\d.]+)'
        ($adv -gt 1.0) -and ($el -gt 0) -and (($adv / $el) -lt 1.35)
    } 'advanced/elapsed < 1.35 after playbackRate=2'
    Check 'no ended/error while live' $run.Exit {
        param($t)
        $end = ($t -split 'final: ')[-1]
        $end -match 'ended=0' -and $end -match 'err=null' -and $run.Exit -match 'afterPlay:.*ended=0'
    } 'ended=0 err=null'
    Check 'decoder produces frames' $run.Text {
        param($t) $t -match 'live first frame 640x360' -and $t -match 'frameValid=1'
    } 'debug: live first frame 640x360 + frameValid=1'
} finally {
    Stop-Fixture -Proc $server -Port $port
}

# --- 2. peer disconnect -> MEDIA_ERR_NETWORK, ended=0 -------------------------
Write-Host '== live: peer disconnect surfaces error.code=2'

$port = $basePort + 1
$server = $null
try {
    $server = Start-Fixture -Port $port -CloseAfter 4.5
    $enc = [uri]::EscapeDataString("rtsp://127.0.0.1:$port/live")
    $run = Probe -Query "$pages\cap_media_real.html?src=$enc" -Script "$pages\cap_media_live_error.js" -Settle 18000

    Check 'error event with code 2' $run.Exit {
        param($t) $t -match 'errorEvent=1' -and $t -match 'err=2'
    } 'errorEvent=1 err=2'
    Check 'disconnect is not ended' $run.Exit {
        param($t) $t -match 'ended=0' -and $t -match 'paused=1'
    } 'ended=0 paused=1'
    Check 'element drops to HAVE_NOTHING' $run.Exit {
        param($t) $t -match 'rs=0' -and $t -match 'ns=1' -and $t -match 'srcKept=1'
    } 'rs=0 ns=1 srcKept=1'
    Check 'decoder exit noticed' $run.Text {
        param($t) $t -match 'live decoder exited'
    } 'debug: live decoder exited'
} finally {
    Stop-Fixture -Proc $server -Port $port
}

# --- 3. reconnect after error: load()+play() recovers -------------------------
Write-Host '== live: load()+play() reconnects after peer disconnect'

$port = $basePort + 2
$server = $null
try {
    $server = Start-Fixture -Port $port -CloseAfter 4.5
    $enc = [uri]::EscapeDataString("rtsp://127.0.0.1:$port/live")
    $run = Probe -Query "$pages\cap_media_real.html?src=$enc&reconnect=1" `
                 -Script "$pages\cap_media_live_error.js" -Settle 22000

    Check 'first session still errors with code 2' $run.Exit {
        param($t) $t -match 'errorEvent=1' -and $t -match 'err=2'
    } 'errorEvent=1 err=2'
    Check 'second session recovers' $run.Exit {
        param($t) $t -match 'recovered=1'
    } 'recovered=1'
    Check 'recovered element is live video again' $run.Exit {
        param($t)
        $t -match 'errAfter=null' -and $t -match 'durAfter=0\.00' -and
        $t -match 'dimAfter=640x360' -and $t -match 'endedAfter=0' -and
        $t -match 'ctAfter=0\.'
    } 'errAfter=null durAfter=0.00 dimAfter=640x360 ct>0 endedAfter=0'
} finally {
    Stop-Fixture -Proc $server -Port $port
}

# --- 4. finite stream mode: paced clock, pause/resume, no ended ---------------
Write-Host '== finite: streamMode=finite paced clock + pause/resume'

$port = $basePort + 3
$server = $null
try {
    $server = Start-Fixture -Port $port
    $enc = [uri]::EscapeDataString("rtsp://127.0.0.1:$port/live")
    $run = Probe -Query "$pages\cap_media_real.html?src=$enc" -Script "$pages\cap_media_finite_state.js" -Settle 22000

    Check 'streamMode round-trips' $run.Exit { param($t) $t -match 'modeSet=1' } 'modeSet=1'
    Check 'finite clock advances and pause freezes it' $run.Exit {
        param($t)
        $adv = Number $t 'resumed: advanced=([\d.]+) elapsed=([\d.]+)'
        $el  = Number $t 'resumed: advanced=[\d.]+ elapsed=([\d.]+)'
        ($t -match 'afterPlay:.*real=true.*mode=finite.*err=null') -and
        ($t -match 'pauseDrift=0\.000') -and ($adv -gt 0.8) -and ($el -gt 0) -and
        ([math]::Abs($adv - $el) -lt 0.35)
    } 'real=true mode=finite pauseDrift=0.000; advanced within 0.35 s of elapsed'
    Check 'finite stream does not end or error while data flows' $run.Exit {
        param($t) ($t -split 'final: ')[-1] -match 'ended=0' -and $t -match 'err=null' -and $t -notmatch 'errorEvent'
    } 'ended=0 err=null'
} finally {
    Stop-Fixture -Proc $server -Port $port
}

# --- 5. finite stream natural end -> ended (not error) ------------------------
Write-Host '== finite: decoder end dispatches ended, not error'

$port = $basePort + 4
$server = $null
try {
    $server = Start-Fixture -Port $port -CloseAfter 4.5
    $enc = [uri]::EscapeDataString("rtsp://127.0.0.1:$port/live")
    $run = Probe -Query "$pages\cap_media_real.html?src=$enc" -Script "$pages\cap_media_finite_end.js" -Settle 20000

    Check 'streamMode defaults to auto and can be set' $run.Exit {
        param($t) $t -match 'modeGet=auto' -and $t -match 'modeAfter=finite'
    } 'modeGet=auto modeAfter=finite'
    Check 'natural end -> ended event, no error event' $run.Exit {
        param($t) $t -match 'endedEvent=1' -and $t -match 'errorEvent=0'
    } 'endedEvent=1 errorEvent=0'
    Check 'ended state: ended=1 paused=1 err=null src kept' $run.Exit {
        param($t) $t -match 'ended=1' -and $t -match 'paused=1' -and $t -match 'err=null' -and $t -match 'srcKept=1'
    } 'ended=1 paused=1 err=null srcKept=1'
    Check 'finite end logged' $run.Text { param($t) $t -match 'finite stream ended' } 'debug: finite stream ended'
} finally {
    Stop-Fixture -Proc $server -Port $port
}

Write-Host ''
if ($failures -eq 0) {
    Write-Host ("MEDIA-LIVE=PASS ({0} skipped)" -f $skips)
    exit 0
}

Write-Host ("MEDIA-LIVE=FAIL ({0} assertion(s), {1} skipped)" -f $failures, $skips)
exit 1