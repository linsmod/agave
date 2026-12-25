# tools/measure_app_memory.ps1
#
# Measure agave_app.exe private/working-set memory for the standard memory
# scenarios (memapp_none / navsmall / navmemapp / Argus) and capture the
# app_host diagnostics enabled by AGB_* / ANT_* environment variables.
#
# This is the reusable version of the ad-hoc measure_buckets script: it sets
# the diagnostic env vars only for the child process, restores them afterwards,
# backs up only the log bytes appended during each run, and writes artifacts to
# debug\mem_<timestamp>\ unless -OutDir is given.
#
# Usage:
#   pwsh -File tools/measure_app_memory.ps1 -Scenario all
#   pwsh -File tools/measure_app_memory.ps1 -Scenario argus -Seconds 20
#   pwsh -File tools/measure_app_memory.ps1 -Scenario argus -Heaps -MallocTrace -Untracked
#   pwsh -File tools/measure_app_memory.ps1 -Scenario memapp_none -CodeUnits -JitTrace
#   pwsh -File tools/measure_app_memory.ps1 -Scenario argus -EnableStats
#
# Notes:
# - Clean PRIV/WS baseline: use only the default AGB_MEM_MAP=1. Do NOT combine
#   with -EnableStats: the view-side eval used for [VSTATS] adds code units each
#   poll and inflates cage/PRIV measurements.
# - -MallocTrace enables the malloc/HeapAlloc trace table and writes to stderr;
#   it is for site attribution, not for PRIV/WS comparison. -nosym is set by
#   this script so dbghelp PDB symbols do not inflate the process by 100MB+.
# - -Untracked requires -MallocTrace and -Heaps; it is enabled automatically.
# - The app log is normally %TEMP%\agave_app.log, with fallback to the exe
#   directory (build-zig-native\agave_app.log) if opening the temp file fails.

param(
    [ValidateSet('all', 'memapp_none', 'navsmall', 'navmemapp', 'argus')]
    [string]$Scenario = 'all',
    [int]$Seconds = 0,
    [string]$OutDir = '',
    [string]$ArgusPath = 'H:\迅雷下载\山寨版Argus-win32-x64 (1)\resources\app',
    [string]$BuildDir = 'build-zig-native',
    [int]$ProbeIntervalMs = 3000,
    [int]$StatsIntervalMs = 3000,
    [switch]$Heaps,
    [switch]$MallocTrace,
    [switch]$Untracked,
    [switch]$CodeUnits,
    [switch]$JitTrace,
    [switch]$ArenaTrace,
    [switch]$EnableStats,
    [switch]$HeapTrim,
    [switch]$DropViewEval,
    [switch]$NoDwm,
    [switch]$Help
)

$ErrorActionPreference = 'Stop'

if ($Help) {
    Get-Content -LiteralPath $PSCommandPath -TotalCount 29 | ForEach-Object { Write-Host $_ }
    Write-Host ''
    Write-Host 'Switches: -Heaps -MallocTrace -Untracked -CodeUnits -JitTrace -ArenaTrace -EnableStats'
    Write-Host '          -HeapTrim -DropViewEval -NoDwm; tuning: -Seconds -OutDir -ArgusPath'
    Write-Host '          -BuildDir -ProbeIntervalMs -StatsIntervalMs'
    exit 0
}

$root = Split-Path -Parent $PSScriptRoot
$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$exe = Join-Path $build 'agave_app.exe'
if (-not (Test-Path $exe)) { throw "agave_app.exe not found: $exe" }
if (-not (Test-Path (Join-Path $build 'agave_app.log')) -and -not $env:TEMP) {
    throw "Cannot resolve app log directory (TEMP is empty)"
}
if ($Untracked) { $MallocTrace = $true; $Heaps = $true }

if (-not $OutDir) {
    $OutDir = Join-Path $root ('debug\mem_{0}' -f (Get-Date -Format 'yyyyMMdd_HHmmss'))
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$scenarios = @(
    @{ Name = 'memapp_none'; Args = 'memapp_none'; Seconds = 9 },
    @{ Name = 'navsmall';    Args = 'navsmall';    Seconds = 9 },
    @{ Name = 'navmemapp';   Args = 'navmemapp';   Seconds = 24 },
    @{ Name = 'argus';       Args = ('"' + $ArgusPath + '"'); Seconds = 24 }
)
if ($Scenario -ne 'all') {
    $scenarios = @($scenarios | Where-Object { $_.Name -eq $Scenario })
}

$envNames = @(
    'AGB_MEM_MAP', 'AGB_MEM_MAP_INTERVAL_MS',
    'AGB_MEM_HEAPS', 'AGB_MEM_HEAPS_INTERVAL_MS', 'AGB_MEM_HEAPS_UNTRACKED',
    'AGB_MALLOC_TRACE', 'AGB_MALLOC_TRACE_INTERVAL_MS', 'AGB_MALLOC_TRACE_NOSYM',
    'AGB_MEM_STATS', 'AGB_MEM_STATS_INTERVAL_MS',
    'AGB_HEAP_TRIM', 'AGB_DROP_VIEW_EVAL', 'AGB_NO_DWM',
    'ANT_CODE_UNITS_TRACE', 'ANT_JIT_TRACE', 'ANT_ARENA_TRACE'
)
$savedEnv = @{}
foreach ($n in $envNames) {
    $savedEnv[$n] = [Environment]::GetEnvironmentVariable($n, 'Process')
}

function Set-ChildEnv($name, $value) {
    if ($null -eq $value) {
        Remove-Item -LiteralPath ("Env:" + $name) -ErrorAction SilentlyContinue
    } else {
        [Environment]::SetEnvironmentVariable($name, [string]$value, 'Process')
    }
}

function Restore-ChildEnv() {
    foreach ($n in $envNames) {
        Set-ChildEnv $n $savedEnv[$n]
    }
}

function Read-Appended([string]$path, [long]$before) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $fs = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $cur = $fs.Length
        $start = if ($cur -lt $before) { 0 } else { $before }
        if ($cur -le $start) { return '' }
        [void]$fs.Seek($start, [IO.SeekOrigin]::Begin)
        $buf = New-Object byte[] ($cur - $start)
        $read = 0
        while ($read -lt $buf.Length) {
            $n = $fs.Read($buf, $read, $buf.Length - $read)
            if ($n -le 0) { break }
            $read += $n
        }
        return [Text.Encoding]::UTF8.GetString($buf, 0, $read)
    } finally {
        $fs.Dispose()
    }
}

function Format-KeyLines([string]$text, [string]$pattern) {
    if (-not $text) { return }
    $lines = $text -split "`r?`n" | Where-Object { $_ -match $pattern }
    if ($lines) { $lines | ForEach-Object { Write-Host "  $_" } }
}

$logPaths = @()
$tempLog = if ($env:TEMP) { Join-Path $env:TEMP 'agave_app.log' } else { '' }
foreach ($p in @($tempLog, (Join-Path $build 'agave_app.log'))) {
    if ($p -and ($logPaths -notcontains $p)) { $logPaths += $p }
}

$summaryPath = Join-Path $OutDir 'summary.txt'
"scenario,seconds,maxPrivateMB,lastPrivateMB,maxWSMB,lastWSMB,logLines,exit" | Out-File -FilePath $summaryPath -Encoding UTF8

try {
    foreach ($sc in $scenarios) {
        foreach ($n in $envNames) { Set-ChildEnv $n $null }
        $sec = if ($Seconds -gt 0) { $Seconds } else { $sc.Seconds }

        Set-ChildEnv 'AGB_MEM_MAP' '1'
        Set-ChildEnv 'AGB_MEM_MAP_INTERVAL_MS' "$ProbeIntervalMs"
        if ($Heaps) {
            Set-ChildEnv 'AGB_MEM_HEAPS' '1'
            Set-ChildEnv 'AGB_MEM_HEAPS_INTERVAL_MS' "$ProbeIntervalMs"
        }
        if ($MallocTrace) {
            Set-ChildEnv 'AGB_MALLOC_TRACE' '1'
            Set-ChildEnv 'AGB_MALLOC_TRACE_NOSYM' '1'
            Set-ChildEnv 'AGB_MALLOC_TRACE_INTERVAL_MS' "$ProbeIntervalMs"
        }
        if ($Untracked) { Set-ChildEnv 'AGB_MEM_HEAPS_UNTRACKED' '1' }
        if ($CodeUnits) { Set-ChildEnv 'ANT_CODE_UNITS_TRACE' '1' }
        if ($JitTrace) { Set-ChildEnv 'ANT_JIT_TRACE' '1' }
        if ($ArenaTrace) { Set-ChildEnv 'ANT_ARENA_TRACE' '1' }
        if ($EnableStats) {
            Set-ChildEnv 'AGB_MEM_STATS' '1'
            Set-ChildEnv 'AGB_MEM_STATS_INTERVAL_MS' "$StatsIntervalMs"
            Write-Warning 'AGB_MEM_STATS polling runs a view-side eval each interval and adds code units; do not use its numbers for clean PRIV/cage comparison.'
        }
        if ($HeapTrim) { Set-ChildEnv 'AGB_HEAP_TRIM' '1' }
        if ($DropViewEval) { Set-ChildEnv 'AGB_DROP_VIEW_EVAL' '1' }
        if ($NoDwm) { Set-ChildEnv 'AGB_NO_DWM' '1' }

        $before = @{}
        foreach ($p in $logPaths) {
            $before[$p] = if (Test-Path -LiteralPath $p) { (Get-Item -LiteralPath $p).Length } else { 0 }
        }

        $outFile = Join-Path $OutDir ($sc.Name + '.out.txt')
        $errFile = Join-Path $OutDir ($sc.Name + '.err.txt')
        $logFile = Join-Path $OutDir ($sc.Name + '.log')
        $proc = Start-Process -FilePath $exe -ArgumentList $sc.Args -WorkingDirectory $build `
            -RedirectStandardOutput $outFile -RedirectStandardError $errFile -PassThru
        $maxPriv = 0.0
        $maxWs = 0.0
        $lastPriv = 0.0
        $lastWs = 0.0
        $steps = [int]($sec * 10)
        for ($i = 0; $i -lt $steps -and -not $proc.HasExited; $i++) {
            Start-Sleep -Milliseconds 100
            $proc.Refresh()
            if ($proc.HasExited) { break }
            $lastPriv = [math]::Round($proc.PrivateMemorySize64 / 1MB, 2)
            $lastWs = [math]::Round($proc.WorkingSet64 / 1MB, 2)
            if ($lastPriv -gt $maxPriv) { $maxPriv = $lastPriv }
            if ($lastWs -gt $maxWs) { $maxWs = $lastWs }
        }
        $exitCode = 'running'
        if (-not $proc.HasExited) {
            try { $proc.Kill() } catch {}
            $proc.WaitForExit(3000) | Out-Null
            $exitCode = 'killed'
        } else {
            $exitCode = $proc.ExitCode
        }
        Start-Sleep -Milliseconds 300

        $logText = ''
        foreach ($p in $logPaths) {
            $chunk = Read-Appended $p $before[$p]
            if ($chunk) {
                if ($logText) { $logText += "`r`n" }
                $logText += $chunk
            }
        }
        $logText | Out-File -FilePath $logFile -Encoding UTF8 -NoNewline

        $errText = if (Test-Path -LiteralPath $errFile) { Get-Content -LiteralPath $errFile -Raw -ErrorAction SilentlyContinue } else { '' }
        $logLines = if ($logText) { ($logText -split "`r?`n").Count } else { 0 }
        $row = '{0},{1},{2},{3},{4},{5},{6},{7}' -f $sc.Name, $sec, $maxPriv, $lastPriv, $maxWs, $lastWs, $logLines, $exitCode
        Add-Content -Path $summaryPath -Value $row

        Write-Host ("===== {0} (seconds={1}) maxPrivate={2}MB lastPrivate={3}MB maxWS={4}MB =====" -f $sc.Name, $sec, $maxPriv, $lastPriv, $maxWs)
        Format-KeyLines $logText '\[memmap \+|\[memheap \+.*total busy|\[memstats \+|\[ASTATS \+|\[VSTATS\]|\[trim\]'
        Format-KeyLines $errText '\[mtrace \+|\[mtrace\] installed|\[cu:(pre|post)-sweep\].*units=|\[jit\] release|\[arena\] trim'
    }
} finally {
    Restore-ChildEnv
}

Write-Host ("artifacts: {0}" -f $OutDir)
Write-Host ("summary : {0}" -f $summaryPath)