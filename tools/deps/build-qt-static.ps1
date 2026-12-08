# Attempts a fully static Qt build (qtbase, qtsvg, qtpdf) with MSVC.
#
# This is an experiment recorded for the compliance report: Qt PDF depends on
# PDFium, which needs a Chromium toolchain, so the script keeps every step's
# log and reports exactly where the attempt stops. Nothing is installed
# globally; everything stays under .deps.

[CmdletBinding()]
param(
    [string]$Prefix,
    [switch]$ConfigureOnly
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $Prefix) {
    $Prefix = Join-Path $repoRoot '.deps\qt-static'
}
$sourceRoot = Join-Path $repoRoot '.deps\qt-src'
$logRoot = Join-Path $repoRoot '.deps\qt-static-logs'
New-Item -ItemType Directory -Force -Path $logRoot | Out-Null

$vsWhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = (& $vsWhere -latest -products * -property installationPath | Select-Object -First 1)
if (-not $vsPath) { throw 'Visual Studio was not found.' }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
$vsCMake = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
$vsNinja = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'

# Never let an MSYS toolchain leak into an MSVC build.
$env:PATH = (($env:PATH -split ';' | Where-Object { $_ -and $_ -notmatch 'msys64' }) -join ';')
$env:PATH = "$vsCMake;$vsNinja;$env:PATH"

function Invoke-Step {
    param([string]$Name, [string]$WorkingDirectory, [string]$Command)
    Write-Host "== $Name"
    $log = Join-Path $logRoot "$Name.log"
    cmd /c "call `"$vcvars`" >nul 2>&1 && cd /d `"$WorkingDirectory`" && $Command > `"$log`" 2>&1"
    $exitCode = $LASTEXITCODE
    Write-Host "   exit $exitCode (log: $log)"
    return $exitCode
}

$qtbase = Join-Path $sourceRoot 'qtbase'
if (-not (Test-Path (Join-Path $qtbase 'configure.bat'))) {
    throw "Qt base source is missing at $qtbase"
}

$configure = "configure.bat -static -release -prefix `"$Prefix`" -nomake examples -nomake tests -no-feature-sql"
$exitCode = Invoke-Step -Name 'qtbase-configure' -WorkingDirectory $qtbase -Command $configure
if ($exitCode -ne 0) {
    Write-Host 'Qt base configuration failed; see the log.'
    exit $exitCode
}
if ($ConfigureOnly) {
    exit 0
}

$exitCode = Invoke-Step -Name 'qtbase-build' -WorkingDirectory $qtbase -Command 'cmake --build . --parallel'
if ($exitCode -ne 0) { exit $exitCode }
$exitCode = Invoke-Step -Name 'qtbase-install' -WorkingDirectory $qtbase -Command 'cmake --install .'
if ($exitCode -ne 0) { exit $exitCode }

foreach ($module in 'qtsvg', 'qtpdf') {
    $moduleRoot = Join-Path $sourceRoot $module
    if (-not (Test-Path $moduleRoot)) {
        Write-Warning "Module source $module is missing."
        continue
    }
    $qtConfigureModule = Join-Path $Prefix 'bin\qt-configure-module.bat'
    $exitCode = Invoke-Step -Name "$module-configure" -WorkingDirectory $moduleRoot -Command "`"$qtConfigureModule`" ."
    if ($exitCode -ne 0) {
        Write-Host "$module configuration failed (recorded in the log)."
        exit $exitCode
    }
    $exitCode = Invoke-Step -Name "$module-build" -WorkingDirectory $moduleRoot -Command 'cmake --build . --parallel'
    if ($exitCode -ne 0) { exit $exitCode }
    $exitCode = Invoke-Step -Name "$module-install" -WorkingDirectory $moduleRoot -Command 'cmake --install .'
    if ($exitCode -ne 0) { exit $exitCode }
}

Write-Host 'Static Qt build completed.'
