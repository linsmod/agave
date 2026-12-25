# tools/deploy_dist.ps1
#
# Copy the staged agave_app distribution to an existing app directory.
# Defaults:
#   source: E:\mybrowsers\agave\build-zig-release\dist
#   target: H:\迅雷下载\山寨版Argus-win32-x64 (1)
#
# Only files present in dist are overwritten/added; the target's resources\app
# (read-only Argus source), agave.bat and unrelated files stay untouched.
#
# Usage:
#   pwsh -File tools/deploy_dist.ps1
#   pwsh -File tools/deploy_dist.ps1 -DistDir E:\out\agave-dist -Target "H:\some\app"

param(
    [string]$DistDir = '',
    [string]$Target = 'H:\迅雷下载\山寨版Argus-win32-x64 (1)'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$dist = if ($DistDir) {
    if ([IO.Path]::IsPathRooted($DistDir)) { $DistDir } else { Join-Path $root $DistDir }
} else {
    Join-Path $root 'build-zig-release\dist'
}

function Fail([string]$message) {
    Write-Host "deploy failed: $message" -ForegroundColor Red
    exit 1
}

function Copy-Tree([string]$src, [string]$dst) {
    New-Item -ItemType Directory -Force -Path $dst | Out-Null
    Get-ChildItem -LiteralPath $src -Force | ForEach-Object {
        $to = Join-Path $dst $_.Name
        if ($_.PSIsContainer) {
            Copy-Tree $_.FullName $to
        } else {
            Copy-Item -LiteralPath $_.FullName -Destination $to -Force
        }
    }
}

if (-not (Test-Path -LiteralPath $dist)) {
    Fail "dist directory not found: $dist (run the dist command first)"
}
if (-not (Test-Path -LiteralPath $Target)) {
    Fail "target directory not found: $Target"
}
if (-not (Test-Path -LiteralPath (Join-Path $dist 'agave_app.exe'))) {
    Fail "dist is incomplete (missing agave_app.exe): $dist"
}

$running = @(Get-Process -Name 'agave_app' -ErrorAction SilentlyContinue | Where-Object {
    $_.Path -and $_.Path.StartsWith($Target, [StringComparison]::OrdinalIgnoreCase)
})
if ($running.Count -gt 0) {
    $who = ($running | ForEach-Object { "agave_app (pid $($_.Id))" }) -join ', '
    Fail "close the running app first: $who"
}

Write-Host "copying $dist -> $Target"
try {
    Get-ChildItem -LiteralPath $dist -Force | ForEach-Object {
        if ($_.PSIsContainer) {
            Copy-Tree $_.FullName (Join-Path $Target $_.Name)
            Write-Host "copied $($_.Name)\"
        } else {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $Target $_.Name) -Force
            Write-Host "copied $($_.Name)"
        }
    }
} catch {
    Fail ("copy interrupted (a file may be locked): {0}" -f $_.Exception.Message)
}

Write-Host ("deploy ok: {0}" -f $Target) -ForegroundColor Green
exit 0