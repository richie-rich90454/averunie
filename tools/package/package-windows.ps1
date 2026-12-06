# Assemble the Windows portable distribution described in PLAN.md section 32.
#
# Output:
#   dist/Averunie-x64-portable/          portable directory
#   dist/Averunie-x64-portable.zip      created only after the smoke check passes
#
# Debug builds are refused. The script never copies compiler runtime DLLs from
# the development machine; the Microsoft Visual C++ Redistributable is documented
# as a prerequisite instead.

[CmdletBinding()]
param(
    [string]$BuildDir,
    [string]$OutputDir,
    [string]$QtBin
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path

if (-not $BuildDir) {
    $BuildDir = Join-Path $repoRoot 'build\windows-release'
}
if (-not (Test-Path -LiteralPath $BuildDir)) {
    throw "Build directory '$BuildDir' does not exist. Build the windows-release preset first."
}
$BuildDir = (Resolve-Path -LiteralPath $BuildDir).Path

if (-not $OutputDir) {
    $OutputDir = Join-Path $repoRoot 'dist'
}
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

$Dest = Join-Path $OutputDir 'Averunie-x64-portable'
$ZipPath = Join-Path $OutputDir 'Averunie-x64-portable.zip'

function Invoke-Native {
    param(
        [Parameter(Mandatory)][string]$FilePath,
        [string[]]$Arguments = @()
    )
    & $FilePath @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "'$FilePath $($Arguments -join ' ')' failed with exit code $LASTEXITCODE."
    }
}

function Find-BuildArtifact {
    param([Parameter(Mandatory)][string]$Name)

    $found = @(Get-ChildItem -Path $BuildDir -Recurse -File -Filter $Name -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '[\\/]Debug[\\/]' } |
        Sort-Object LastWriteTime -Descending)
    if ($found.Count -eq 0) {
        return $null
    }
    return $found[0]
}

# ---------------------------------------------------------------- build type --

$cacheFile = Join-Path $BuildDir 'CMakeCache.txt'
if (-not (Test-Path -LiteralPath $cacheFile)) {
    throw "CMakeCache.txt was not found in '$BuildDir'. Configure and build the windows-release preset first."
}

$buildType = ''
$version = '0.1.0'
$buildTypeMatch = Select-String -Path $cacheFile -Pattern '^CMAKE_BUILD_TYPE:[^=]*=(.*)$' | Select-Object -First 1
if ($buildTypeMatch) {
    $buildType = $buildTypeMatch.Matches[0].Groups[1].Value.Trim()
}
$versionMatch = Select-String -Path $cacheFile -Pattern '^CMAKE_PROJECT_VERSION:[^=]*=(.*)$' | Select-Object -First 1
if ($versionMatch) {
    $version = $versionMatch.Matches[0].Groups[1].Value.Trim()
}

if ([string]::IsNullOrWhiteSpace($buildType)) {
    throw "Could not determine CMAKE_BUILD_TYPE from '$cacheFile'. Refusing to package an unknown configuration."
}
if ($buildType -match '^[Dd]ebug$') {
    throw "Refusing to package a Debug build (CMAKE_BUILD_TYPE=$buildType). Build the windows-release preset instead."
}
if ($buildType -notin @('Release', 'RelWithDebInfo', 'MinSizeRel')) {
    throw "Refusing to package unsupported build type '$buildType'."
}

# --------------------------------------------------------------- artifacts ---

$requiredExe = Find-BuildArtifact -Name 'Averunie.exe'
if (-not $requiredExe) {
    throw "Averunie.exe was not found under '$BuildDir'. Build the windows-release preset first."
}
if ($requiredExe.FullName -match '[\\/]Debug[\\/]') {
    throw "The located Averunie.exe is a Debug artifact: $($requiredExe.FullName)"
}

$artifacts = @($requiredExe)
foreach ($optional in 'AverunieWorker.exe', 'averunie-cli.exe') {
    $candidate = Find-BuildArtifact -Name $optional
    if ($candidate) {
        $artifacts += $candidate
    }
    else {
        Write-Warning "$optional was not found in '$BuildDir'; it will not be included."
    }
}

# ----------------------------------------------------------------- staging ---

if (Test-Path -LiteralPath $Dest) {
    Write-Host "Removing previous staging directory '$Dest'..."
    Remove-Item -LiteralPath $Dest -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $Dest | Out-Null

foreach ($artifact in $artifacts) {
    Copy-Item -LiteralPath $artifact.FullName -Destination $Dest -Force
    Write-Host "Copied $($artifact.Name)"
}

# ------------------------------------------------------------------- Qt ------

$windeployqt = $null
if ($QtBin) {
    $candidate = Join-Path $QtBin 'windeployqt.exe'
    if (Test-Path -LiteralPath $candidate) { $windeployqt = $candidate }
}
if (-not $windeployqt -and $env:QT_ROOT) {
    $candidate = Join-Path $env:QT_ROOT 'bin\windeployqt.exe'
    if (Test-Path -LiteralPath $candidate) { $windeployqt = $candidate }
}
if (-not $windeployqt) {
    $qtRoot = Join-Path $repoRoot '.deps\Qt'
    if (Test-Path -LiteralPath $qtRoot) {
        $candidates = @(Get-ChildItem -Path $qtRoot -Recurse -File -Filter 'windeployqt.exe' -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending)
        if ($candidates.Count -gt 0) { $windeployqt = $candidates[0].FullName }
    }
}
if (-not $windeployqt) {
    $command = Get-Command 'windeployqt.exe' -ErrorAction SilentlyContinue
    if ($command) { $windeployqt = $command.Source }
}

if ($windeployqt) {
    Write-Host "Deploying Qt runtime with '$windeployqt'..."
    foreach ($artifact in $artifacts) {
        $exe = Join-Path $Dest $artifact.Name
        Invoke-Native $windeployqt @(
            '--release', '--no-translations', '--no-compiler-runtime',
            '--dir', $Dest, $exe
        )
    }
}
else {
    Write-Warning 'windeployqt.exe was not found. Qt libraries and plugins were not deployed; pass -QtBin or place Qt under .deps/Qt.'
}

# ------------------------------------------------------- themes and fonts ---

$themes = Join-Path $repoRoot 'resources\themes'
if (Test-Path -LiteralPath $themes) {
    $target = Join-Path $Dest 'themes'
    New-Item -ItemType Directory -Force -Path $target | Out-Null
    Copy-Item -Path (Join-Path $themes '*') -Destination $target -Recurse -Force
}

$fonts = Join-Path $repoRoot 'resources\fonts'
if (Test-Path -LiteralPath $fonts) {
    $target = Join-Path $Dest 'fonts\NotoSans'
    New-Item -ItemType Directory -Force -Path $target | Out-Null
    Copy-Item -Path (Join-Path $fonts '*') -Destination $target -Recurse -Force
}

# --------------------------------------------------------------- models -----

$models = Join-Path $repoRoot 'models'
if (Test-Path -LiteralPath $models) {
    Copy-Item -LiteralPath $models -Destination (Join-Path $Dest 'models') -Recurse -Force
    Write-Host 'Copied models directory.'
}

# -------------------------------------------------------------- licenses ----

$destLicenses = Join-Path $Dest 'licenses'
New-Item -ItemType Directory -Force -Path (Join-Path $destLicenses 'application') | Out-Null
$appLicense = Join-Path $repoRoot 'LICENSE'
if (Test-Path -LiteralPath $appLicense) {
    Copy-Item -LiteralPath $appLicense -Destination (Join-Path $destLicenses 'application\LICENSE-GPL-3.0-or-later.txt') -Force
}
$licenses = Join-Path $repoRoot 'licenses'
if (Test-Path -LiteralPath $licenses) {
    Copy-Item -Path (Join-Path $licenses '*') -Destination $destLicenses -Recurse -Force
}

# ----------------------------------------------- portable runtime layout ----

foreach ($directory in 'data', 'cache', 'logs') {
    New-Item -ItemType Directory -Force -Path (Join-Path $Dest $directory) | Out-Null
}
New-Item -ItemType File -Force -Path (Join-Path $Dest 'portable.flag') | Out-Null

$readme = @"
Averunie $version - Windows x64 portable distribution
====================================================

Run Averunie.exe. No installer, administrator rights or system-wide
configuration are required. Application data is kept in the data, cache and
logs directories next to the executable (portable.flag enables portable mode).

Prerequisite
------------
Microsoft Visual C++ Redistributable for Visual Studio 2015-2022 (x64):
https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist

The compiler runtime is not bundled with this distribution.

Command line
------------
averunie-cli.exe --help
averunie-cli.exe --version

Licenses
--------
See the licenses directory for the application license (GPL-3.0-or-later),
third-party notices and the generated software bill of materials.
"@
[System.IO.File]::WriteAllText((Join-Path $Dest 'README.txt'), $readme, (New-Object System.Text.UTF8Encoding($false)))

# ------------------------------------------------------------ smoke check ---

$appExe = Join-Path $Dest 'Averunie.exe'
if (-not (Test-Path -LiteralPath $appExe)) {
    throw "Averunie.exe is missing from '$Dest'."
}

Write-Host 'Smoke check: Averunie.exe --version'
$process = Start-Process -FilePath $appExe -ArgumentList '--version' -WorkingDirectory $Dest -PassThru -WindowStyle Hidden
if (-not $process.WaitForExit(15000)) {
    try { $process.Kill() } catch { }
    throw 'Averunie.exe --version did not exit within 15 seconds.'
}
if ($process.ExitCode -ne 0) {
    throw "Averunie.exe --version exited with code $($process.ExitCode). The package was not created."
}

# ------------------------------------------------------------------- ZIP ----

if (Test-Path -LiteralPath $ZipPath) {
    Remove-Item -LiteralPath $ZipPath -Force
}
Write-Host "Creating '$ZipPath'..."
Compress-Archive -Path $Dest -DestinationPath $ZipPath -CompressionLevel Optimal

Write-Host "Portable distribution ready: $ZipPath"
