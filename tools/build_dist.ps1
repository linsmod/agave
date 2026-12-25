# tools/build_dist.ps1
#
# Build the Release configuration (unless -SkipBuild) and stage the minimal
# runnable agave_app distribution into <build-dir>\dist:
#   agave_app.exe + libagave.dll + antjsb.dll
#   app_runtime\ (bootstrap.js / electron.js / view_bridge.js)
#   prelude.js / polyfills.js (+ internal.js / downloads.html / inspector assets)
#   fonts\*.ttf
#
# The app source itself (resources\app) is deliberately NOT copied: deploy to
# an existing app directory and keep that directory's resources\app untouched.
#
# Usage:
#   pwsh -File tools/build_dist.ps1
#   pwsh -File tools/build_dist.ps1 -SkipBuild
#   pwsh -File tools/build_dist.ps1 -BuildDir build-zig-release -OutDir E:\out\agave-dist

param(
    [string]$BuildDir = 'build-zig-release',
    [string]$OutDir = '',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$dist = if ($OutDir) {
    if ([IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path $root $OutDir }
} else {
    Join-Path $build 'dist'
}

function Fail([string]$message) {
    Write-Host "dist failed: $message" -ForegroundColor Red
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
    $pwsh = (Get-Process -Id $PID).Path
    if (-not $pwsh) { $pwsh = 'pwsh' }
    & $pwsh -NoProfile -File (Join-Path $PSScriptRoot 'build_project.ps1') -BuildType Release -BuildDir $BuildDir
    if ($LASTEXITCODE -ne 0) {
        Write-Host "dist failed: release build exited with $LASTEXITCODE" -ForegroundColor Red
        exit $LASTEXITCODE
    }
}

if (-not (Test-Path -LiteralPath $build)) {
    Fail "build dir does not exist: $build (run without -SkipBuild first)"
}

$required = @('agave_app.exe', 'libagave.dll', 'antjsb.dll', 'prelude.js', 'polyfills.js')
foreach ($name in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $build $name))) {
        Fail "missing $name in $build; build the Release configuration first"
    }
}
$runtimeDir = Join-Path $build 'app_runtime'
if (-not (Test-Path -LiteralPath (Join-Path $runtimeDir 'bootstrap.js'))) {
    Fail "missing app_runtime\bootstrap.js in $build"
}

if (Test-Path -LiteralPath $dist) {
    Remove-Item -LiteralPath $dist -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $dist | Out-Null

$files = @('agave_app.exe', 'libagave.dll', 'antjsb.dll', 'prelude.js', 'polyfills.js',
           'internal.js', 'downloads.html', 'inspector.js', 'vconsole.min.js')
foreach ($name in $files) {
    $src = Join-Path $build $name
    if (Test-Path -LiteralPath $src) {
        Copy-Item -LiteralPath $src -Destination (Join-Path $dist $name) -Force
        Write-Host "staged $name"
    }
}

Copy-Tree $runtimeDir (Join-Path $dist 'app_runtime')
Write-Host 'staged app_runtime\'

$fontsDir = Join-Path $build 'fonts'
if (Test-Path -LiteralPath $fontsDir) {
    Copy-Tree $fontsDir (Join-Path $dist 'fonts')
    Write-Host 'staged fonts\'
} else {
    Write-Host 'note: no fonts\ directory in build output (system font fallback will be used)' -ForegroundColor Yellow
}

$total = (Get-ChildItem -LiteralPath $dist -Recurse -File | Measure-Object -Property Length -Sum).Sum
Write-Host ("dist ok: {0} ({1:N0} bytes)" -f $dist, $total) -ForegroundColor Green
exit 0