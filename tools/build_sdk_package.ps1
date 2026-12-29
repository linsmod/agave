# tools/build_sdk_package.ps1
#
# Build the Release app_host runtime (unless -SkipBuild) and refresh the local
# npm SDK package directory consumed by repo-external apps:
#   sdk\agave-app-host\dist\win32-x64\
#     agave_app.exe, libagave.dll, antjsb.dll
#     agave\ (prelude.js, polyfills.js, app_runtime\, fonts\)
#
# The source app (resources\app) is NOT included; apps are packed by
# `agave-app pack --out <dir> --name <Name>` from the installed package.
#
# Usage:
#   pwsh -File tools/build_sdk_package.ps1             # Release build + refresh SDK
#   pwsh -File tools/build_sdk_package.ps1 -SkipBuild  # reuse build-zig-release artifacts

param(
    [string]$BuildDir = 'build-zig-release',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$sdkDist = Join-Path $root 'sdk\agave-app-host\dist\win32-x64'
$pwshExe = (Get-Process -Id $PID).Path
if (-not $pwshExe) { $pwshExe = 'pwsh' }

function Fail([string]$message) {
    Write-Host "sdk build failed: $message" -ForegroundColor Red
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

if (-not $SkipBuild) {
    & $pwshExe -NoProfile -File (Join-Path $PSScriptRoot 'build_project.ps1') -BuildType Release -BuildDir $BuildDir
    if ($LASTEXITCODE -ne 0) { Fail "release build exited with $LASTEXITCODE" }
}

if (-not (Test-Path -LiteralPath $build)) {
    Fail "build dir does not exist: $build (run without -SkipBuild first)"
}

# Reuse the organized dist staging (agave_app.exe + dlls + agave\ assets).
& $pwshExe -NoProfile -File (Join-Path $PSScriptRoot 'build_dist.ps1') -SkipBuild -BuildDir $BuildDir
if ($LASTEXITCODE -ne 0) { Fail "build_dist.ps1 exited with $LASTEXITCODE" }

$dist = Join-Path $build 'dist'
foreach ($required in @('agave_app.exe', 'agave\prelude.js')) {
    if (-not (Test-Path -LiteralPath (Join-Path $dist $required))) {
        Fail "staged dist is incomplete (missing $required): $dist"
    }
}

if (Test-Path -LiteralPath $sdkDist) {
    Remove-Item -LiteralPath $sdkDist -Recurse -Force
}
Copy-Tree $dist $sdkDist
if (-not (Test-Path -LiteralPath (Join-Path $sdkDist 'agave_app.exe'))) {
    Fail "SDK stage failed: $sdkDist"
}

$total = (Get-ChildItem -LiteralPath $sdkDist -Recurse -File | Measure-Object -Property Length -Sum).Sum
Write-Host ("sdk ok: {0} ({1:N0} bytes)" -f $sdkDist, $total) -ForegroundColor Green
exit 0