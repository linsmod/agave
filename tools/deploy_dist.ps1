# tools/deploy_dist.ps1
#
# Copy the staged agave_app distribution to an existing app directory.
# New layout (agave_app.exe stays the root entry; no .bat wrapper):
#   <target>\agave_app.exe, libagave.dll, antjsb.dll
#   <target>\agave\prelude.js, polyfills.js, app_runtime\, fonts\
# The previous flat deployment files (prelude.js, polyfills.js, app_runtime\,
# fonts\, browser-only inspector assets) are removed from the target root.
# resources\app (read-only Argus source) and unrelated files stay untouched.
#
# Defaults:
#   source: E:\mybrowsers\agave\build-zig-release\dist
#   target: H:\迅雷下载\山寨版Argus-win32-x64 (1)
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
if (-not (Test-Path -LiteralPath (Join-Path $dist 'agave\prelude.js'))) {
    Fail "dist is incomplete (missing agave\prelude.js): $dist"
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
    # Replace the whole agave\ asset dir so removed/renamed resources cannot
    # linger from an older deployment.
    $targetAssets = Join-Path $Target 'agave'
    if (Test-Path -LiteralPath $targetAssets) {
        Remove-Item -LiteralPath $targetAssets -Recurse -Force
    }

    Get-ChildItem -LiteralPath $dist -Force | ForEach-Object {
        if ($_.PSIsContainer) {
            Copy-Tree $_.FullName (Join-Path $Target $_.Name)
            Write-Host "copied $($_.Name)\"
        } else {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $Target $_.Name) -Force
            Write-Host "copied $($_.Name)"
        }
    }

    # Clean the old flat layout (only files created by earlier agave deploys;
    # resources\app is never touched).
    foreach ($name in @('prelude.js', 'polyfills.js', 'internal.js', 'downloads.html',
                        'inspector.js', 'vconsole.min.js')) {
        $p = Join-Path $Target $name
        if (Test-Path -LiteralPath $p) {
            Remove-Item -LiteralPath $p -Force
            Write-Host "removed legacy $name"
        }
    }
    foreach ($name in @('app_runtime', 'fonts')) {
        $p = Join-Path $Target $name
        if (Test-Path -LiteralPath $p) {
            Remove-Item -LiteralPath $p -Recurse -Force
            Write-Host "removed legacy $name\"
        }
    }
} catch {
    Fail ("copy interrupted (a file may be locked): {0}" -f $_.Exception.Message)
}

Write-Host ("deploy ok: {0}" -f $Target) -ForegroundColor Green
exit 0