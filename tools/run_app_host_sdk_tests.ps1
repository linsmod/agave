# tools/run_app_host_sdk_tests.ps1
#
# End-to-end test for the local app_host SDK npm package (sdk\agave-app-host):
#   - index.js resolves to an existing host exe, cli --version works
#   - dev run through the CLI: file-manager app copy + --selftest (16 checks)
#   - pack: install dir layout, exe rename, resources\app filtering, preserved
#     target files (config.json/logs), clean re-pack, packed exe smoke run
#
# GUI-hosted (same class as run_file_manager_example_test.ps1), stays outside
# the offline suite. Run after `npm run build` staged sdk\agave-app-host\dist.
#
# Usage:
#   pwsh -File tools/run_app_host_sdk_tests.ps1
#   pwsh -File tools/run_app_host_sdk_tests.ps1 -Keep

param(
    [switch]$Keep,
    [int]$TimeoutSec = 30
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$sdkDir = Join-Path $root 'sdk\agave-app-host'
$cli = Join-Path $sdkDir 'cli.js'
$exe = Join-Path $sdkDir 'dist\win32-x64\agave_app.exe'
$fmExample = Join-Path $root 'examples\app_host\file-manager'
$icacls = Join-Path $env:SystemRoot 'System32\icacls.exe'

if (-not (Test-Path -LiteralPath $exe)) {
    Write-Host "SDK runtime not staged: $exe (run 'npm run build' first)" -ForegroundColor Red
    exit 1
}
if (-not (Test-Path -LiteralPath $cli)) { throw "missing CLI: $cli" }
if (-not (Test-Path -LiteralPath $fmExample)) { throw "missing example app: $fmExample" }

$runDir = Join-Path $env:TEMP "agave-sdk-test-$PID"
if (Test-Path -LiteralPath $runDir) { Remove-Item -LiteralPath $runDir -Recurse -Force }
New-Item -ItemType Directory -Path $runDir -Force | Out-Null

$passed = 0
$failed = 0
function Write-Pass([string]$name, [string]$detail = '') {
    $script:passed++
    if ($detail) { Write-Host "  [PASS] $name ($detail)" -ForegroundColor Green }
    else { Write-Host "  [PASS] $name" -ForegroundColor Green }
}
function Write-Fail([string]$name, [string]$detail = '') {
    $script:failed++
    if ($detail) { Write-Host "  [FAIL] $name ($detail)" -ForegroundColor Red }
    else { Write-Host "  [FAIL] $name" -ForegroundColor Red }
}
function Quote-Arg([string]$value) { return '"' + ($value -replace '"', '\"') + '"' }
function Read-Text([string]$path) {
    if (Test-Path -LiteralPath $path) { return Get-Content -LiteralPath $path -Raw -Encoding utf8 }
    return ''
}
function Make-Fixture([string]$fixture) {
    New-Item -ItemType Directory -Force -Path (Join-Path $fixture 'docs\build\deep'), (Join-Path $fixture 'media') | Out-Null
    $utf8 = [Text.UTF8Encoding]::new($false)
    [IO.File]::WriteAllText((Join-Path $fixture 'docs\build\deep\deep.txt'), 'deep', $utf8)
    [IO.File]::WriteAllText((Join-Path $fixture 'docs\readme.md'), '# readme', $utf8)
    [IO.File]::WriteAllBytes((Join-Path $fixture 'media\logo.bin'), (New-Object byte[] 1024))
    [IO.File]::WriteAllText((Join-Path $fixture 'notes.txt'), 'notes', $utf8)
    [IO.File]::WriteAllText((Join-Path $fixture 'zeta.txt'), 'zeta', $utf8)
}
function Get-FmResult([string]$report) {
    if (-not (Test-Path -LiteralPath $report)) { return $null }
    foreach ($line in (Get-Content -LiteralPath $report -Encoding utf8)) {
        if (-not $line.Trim()) { continue }
        try { $obj = $line | ConvertFrom-Json } catch { continue }
        if ($obj.tag -eq 'file-manager-native') { return $obj.data }
    }
    return $null
}

# Low-integrity builds: label the throwaway run dir Low like the other GUI tests.
try {
    $aclText = (& $icacls $exe 2>$null) -join "`n"
    if ($aclText -match 'Low Mandatory Level') {
        & $icacls $runDir /setintegritylevel '(OI)(CI)Low' | Out-Null
    }
} catch {}

$envNames = @(
    'AGAVE_HOST_TEST_API', 'AGAVE_APP_NO_DIALOG', 'AGAVE_HOST_PATHS_ROOT',
    'AGAVE_HOST_TEST_DIALOG', 'AGAVE_HOST_TEST_REPORT'
)
$saved = @{}
foreach ($name in $envNames) { $saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }

try {
    # --- A. package entry + CLI basics -------------------------------------
    $resolved = (& node -e "process.stdout.write(require(process.argv[1]))" $sdkDir 2>&1 | Out-String).Trim()
    if ($resolved -and (Test-Path -LiteralPath $resolved) -and ((Resolve-Path -LiteralPath $resolved).Path -ieq $exe)) {
        Write-Pass 'index.js returns host exe path'
    } else {
        Write-Fail 'index.js returns host exe path' ("got='{0}' expect='{1}'" -f $resolved, $exe)
    }
    $verOut = (& node $cli --version 2>&1 | Out-String).Trim()
    if ($LASTEXITCODE -eq 0 -and $verOut -match '^\d+\.\d+\.\d+') {
        Write-Pass 'cli --version' $verOut
    } else {
        Write-Fail 'cli --version' ("exit={0} out='{1}'" -f $LASTEXITCODE, $verOut)
    }

    # --- B. dev run through the CLI (file-manager --selftest) --------------
    $appDir = Join-Path $runDir 'app-dev'
    Copy-Item -LiteralPath $fmExample -Destination $appDir -Recurse
    $dlgDir = Join-Path $runDir 'dev\dlg'
    $fixture = Join-Path $dlgDir 'picked'
    $pathsRoot = Join-Path $runDir 'dev\paths'
    New-Item -ItemType Directory -Force -Path $pathsRoot | Out-Null
    Make-Fixture $fixture

    $report = Join-Path $runDir 'dev\report.jsonl'
    $outLog = Join-Path $runDir 'dev\out.txt'
    $errLog = Join-Path $runDir 'dev\err.txt'
    $env:AGAVE_HOST_TEST_API = '1'
    $env:AGAVE_APP_NO_DIALOG = '1'
    $env:AGAVE_HOST_PATHS_ROOT = $pathsRoot
    $env:AGAVE_HOST_TEST_DIALOG = $dlgDir
    $env:AGAVE_HOST_TEST_REPORT = $report

    $proc = Start-Process -FilePath 'node' -ArgumentList ((Quote-Arg $cli), (Quote-Arg $appDir), '--selftest') `
        -WorkingDirectory $runDir -PassThru -RedirectStandardOutput $outLog -RedirectStandardError $errLog
    $exited = $proc.WaitForExit($TimeoutSec * 1000)
    if (-not $exited) { try { $proc.Kill() } catch {} }
    $fm = Get-FmResult $report
    $checks = if ($fm) { @($fm.checks) } else { @() }
    $okDev = $exited -and ($proc.ExitCode -eq 0) -and $fm -and ($fm.ok -eq $true) -and
        ($fm.total -ge 15) -and ($fm.passed -eq $fm.total) -and ($checks.Count -ge 15) -and ($fm.rootName -eq 'picked')
    if ($okDev) {
        Write-Pass 'cli dev run: file-manager selftest' ("checks={0}/{1}" -f $fm.passed, $fm.total)
    } else {
        Write-Fail 'cli dev run: file-manager selftest' ("exited={0} code={1} report={2} err={3}" -f `
            $exited, $proc.ExitCode, [bool]$fm, ((Read-Text $errLog) -replace "`r?`n", ' | '))
    }

    # --- C. pack: layout, filtering, preserved files, re-pack --------------
    $outDir = Join-Path $runDir 'installed'
    New-Item -ItemType Directory -Force -Path (Join-Path $outDir 'logs') | Out-Null
    [IO.File]::WriteAllText((Join-Path $outDir 'config.json'), '{"keep":1}', [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText((Join-Path $outDir 'logs\old.log'), 'old', [Text.UTF8Encoding]::new($false))

    & node $cli pack --out $outDir --name FmPack --app $appDir | Out-Null
    $pack1 = $LASTEXITCODE
    $resApp = Join-Path $outDir 'resources\app'
    $layoutOk = ($pack1 -eq 0) -and
        (Test-Path -LiteralPath (Join-Path $outDir 'FmPack.exe')) -and
        (Test-Path -LiteralPath (Join-Path $outDir 'libagave.dll')) -and
        (Test-Path -LiteralPath (Join-Path $outDir 'antjsb.dll')) -and
        (Test-Path -LiteralPath (Join-Path $outDir 'agave\prelude.js')) -and
        (Test-Path -LiteralPath (Join-Path $outDir 'agave\polyfills.js')) -and
        (Test-Path -LiteralPath (Join-Path $outDir 'agave\app_runtime\host\host.js')) -and
        (Test-Path -LiteralPath (Join-Path $resApp 'app.manifest.json')) -and
        (Test-Path -LiteralPath (Join-Path $resApp 'native\index.html')) -and
        (Test-Path -LiteralPath (Join-Path $resApp 'web\apps\file-manager\app.js'))
    if ($layoutOk) { Write-Pass 'pack: install layout' } else { Write-Fail 'pack: install layout' "exit=$pack1" }

    $filterOk = (-not (Test-Path -LiteralPath (Join-Path $resApp 'package.json'))) -and
        (-not (Test-Path -LiteralPath (Join-Path $resApp 'preload.js'))) -and
        (-not (Test-Path -LiteralPath (Join-Path $resApp 'main.js'))) -and
        (-not (Test-Path -LiteralPath (Join-Path $resApp 'node_modules')))
    if ($filterOk) { Write-Pass 'pack: legacy/dev files excluded' } else { Write-Fail 'pack: legacy/dev files excluded' }

    $preserveOk = ((Read-Text (Join-Path $outDir 'config.json')) -match '"keep":1') -and
        (Test-Path -LiteralPath (Join-Path $outDir 'logs\old.log'))
    if ($preserveOk) { Write-Pass 'pack: target config.json/logs preserved' } else { Write-Fail 'pack: target config.json/logs preserved' }

    [IO.File]::WriteAllText((Join-Path $resApp 'stale.txt'), 'stale', [Text.UTF8Encoding]::new($false))
    & node $cli pack --out $outDir --name FmPack --app $appDir | Out-Null
    $repackOk = ($LASTEXITCODE -eq 0) -and (-not (Test-Path -LiteralPath (Join-Path $resApp 'stale.txt'))) -and
        (Test-Path -LiteralPath (Join-Path $resApp 'app.manifest.json')) -and
        ((Read-Text (Join-Path $outDir 'config.json')) -match '"keep":1')
    if ($repackOk) { Write-Pass 'pack: re-pack replaces resources\app cleanly' } else { Write-Fail 'pack: re-pack replaces resources\app cleanly' "exit=$LASTEXITCODE" }

    # --- D. packed app smoke run from the install directory -----------------
# Full 15-check self-test already ran through the CLI dev path above; the
# packed copy only needs to prove it boots, reads the fixture root and exits.
    $dlgDir2 = Join-Path $runDir 'packed\dlg'
    $fixture2 = Join-Path $dlgDir2 'picked'
    $pathsRoot2 = Join-Path $runDir 'packed\paths'
    New-Item -ItemType Directory -Force -Path $pathsRoot2 | Out-Null
    Make-Fixture $fixture2
    $report2 = Join-Path $runDir 'packed\report.jsonl'
    $outLog2 = Join-Path $runDir 'packed\out.txt'
    $errLog2 = Join-Path $runDir 'packed\err.txt'
    New-Item -ItemType Directory -Force -Path (Join-Path $runDir 'packed') | Out-Null
    $env:AGAVE_HOST_PATHS_ROOT = $pathsRoot2
    $env:AGAVE_HOST_TEST_DIALOG = $dlgDir2
    $env:AGAVE_HOST_TEST_REPORT = $report2
    $exe2 = Join-Path $outDir 'FmPack.exe'
    $proc2 = Start-Process -FilePath $exe2 -ArgumentList ((Quote-Arg $resApp), '--smoke') `
        -WorkingDirectory $outDir -PassThru -RedirectStandardOutput $outLog2 -RedirectStandardError $errLog2
    $exited2 = $proc2.WaitForExit($TimeoutSec * 1000)
    if (-not $exited2) { try { $proc2.Kill() } catch {} }
    $fm2 = Get-FmResult $report2
    $okPacked = $exited2 -and ($proc2.ExitCode -eq 0) -and $fm2 -and ($fm2.ok -eq $true) -and
        ($fm2.smoke -eq $true) -and ($fm2.rootName -eq 'picked')
    if ($okPacked) {
        Write-Pass 'packed exe smoke from install dir' ("root={0}" -f $fm2.rootName)
    } else {
        Write-Fail 'packed exe smoke from install dir' ("exited={0} code={1} report={2} err={3}" -f `
            $exited2, $proc2.ExitCode, [bool]$fm2, ((Read-Text $errLog2) -replace "`r?`n", ' | '))
    }
} finally {
    foreach ($name in $envNames) {
        if ($null -eq $saved[$name]) { Remove-Item "Env:$name" -ErrorAction SilentlyContinue }
        else { Set-Item "Env:$name" $saved[$name] }
    }
    if (-not $Keep) { Remove-Item -LiteralPath $runDir -Recurse -Force -ErrorAction SilentlyContinue }
    else { Write-Host "run dir kept: $runDir" }
}

$total = $passed + $failed
if ($failed -eq 0) {
    Write-Host ("SDK=PASS ({0}/{1})" -f $passed, $total) -ForegroundColor Green
    exit 0
}
Write-Host ("SDK=FAIL ({0} passed / {1} failed)" -f $passed, $failed) -ForegroundColor Red
exit 1