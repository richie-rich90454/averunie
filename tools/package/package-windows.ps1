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

# A stale archive from an earlier run must not survive a failed one.
if (Test-Path -LiteralPath $ZipPath) {
    Remove-Item -LiteralPath $ZipPath -Force
}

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
foreach ($requiredName in 'AverunieWorker.exe', 'averunie-cli.exe') {
    $candidate = Find-BuildArtifact -Name $requiredName
    if (-not $candidate) {
        throw "$requiredName was not found under '$BuildDir'. Build the windows-release preset first."
    }
    $artifacts += $candidate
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
if (-not $windeployqt) {
    # Prefer the Qt installation the build was configured against.
    $qt6DirMatch = Select-String -Path $cacheFile -Pattern '^Qt6_DIR:[^=]*=(.*)$' | Select-Object -First 1
    if ($qt6DirMatch) {
        $qt6Dir = $qt6DirMatch.Matches[0].Groups[1].Value.Trim()
        if ($qt6Dir -and (Test-Path -LiteralPath $qt6Dir)) {
            $qtPrefix = Split-Path (Split-Path (Split-Path $qt6Dir -Parent) -Parent) -Parent
            $candidate = Join-Path $qtPrefix 'bin\windeployqt.exe'
            if (Test-Path -LiteralPath $candidate) { $windeployqt = $candidate }
        }
    }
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
            # Qt6Pdf.dll imports Qt6Network.dll, but Averunie never opens a
            # connection: skip the TLS backends and the network-information
            # plugin that are only loaded on demand.
            '--skip-plugin-types', 'tls,networkinformation',
            '--dir', $Dest, $exe
        )
    }
}
else {
    throw 'windeployqt.exe was not found. Pass -QtBin, set QT_ROOT, or place Qt under .deps/Qt.'
}

# ------------------------------------------------------ application manifest ---
# The manifest is shipped as an external manifest because the MSVC resource
# compiler cannot be driven reliably through CMake on non-English toolchains.
# Windows reads Averunie.exe.manifest when the executable has no embedded one.

$manifest = Join-Path $repoRoot 'app\resources\averunie.manifest'
if (Test-Path -LiteralPath $manifest) {
    Copy-Item -LiteralPath $manifest -Destination (Join-Path $Dest 'Averunie.exe.manifest') -Force
    Write-Host 'Copied the application manifest.'
} else {
    Write-Warning "Application manifest not found at $manifest"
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

# ---------------------------------------------------------- verification ---

function Assert-PackagePath {
    param([Parameter(Mandatory)][string]$RelativePath)
    if (-not (Test-Path -LiteralPath (Join-Path $Dest $RelativePath))) {
        throw "The staged package is incomplete: '$RelativePath' is missing from '$Dest'."
    }
}

foreach ($relative in 'Averunie.exe', 'AverunieWorker.exe', 'averunie-cli.exe',
    'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll',
    'platforms\qwindows.dll', 'imageformats',
    'portable.flag', 'data', 'cache', 'logs', 'licenses') {
    Assert-PackagePath -RelativePath $relative
}

$imageFormats = @(Get-ChildItem -Path (Join-Path $Dest 'imageformats') -File -Filter '*.dll')
if ($imageFormats.Count -eq 0) {
    throw "No image format plugins were deployed to '$Dest\imageformats'."
}
if ((Test-Path -LiteralPath (Join-Path $Dest 'Qt6Pdf.dll')) -and
    -not (Test-Path -LiteralPath (Join-Path $Dest 'imageformats\qpdf.dll'))) {
    throw "Qt PDF is deployed but the 'imageformats\qpdf.dll' plugin is missing."
}
$licenseFiles = @(Get-ChildItem -Path (Join-Path $Dest 'licenses') -Recurse -File)
if ($licenseFiles.Count -eq 0) {
    throw "No license files were staged into '$Dest\licenses'."
}

$pdbFiles = @(Get-ChildItem -Path $Dest -Recurse -File -Filter '*.pdb')
if ($pdbFiles.Count -gt 0) {
    throw "The package contains symbol files: $($pdbFiles.Name -join ', ')"
}

# A file ending in 'd.dll' is a Debug Qt library when its release-named
# sibling exists (Qt6Cored.dll next to Qt6Core.dll, qwindowsd.dll next to
# qwindows.dll). Names such as qcertonlybackend.dll are release builds.
$qtBinDir = Split-Path -Parent $windeployqt
$debugDlls = @(Get-ChildItem -Path $Dest -Recurse -File -Filter '*d.dll' | Where-Object {
        $releaseName = $_.Name.Substring(0, $_.Name.Length - 5) + '.dll'
        (Test-Path -LiteralPath (Join-Path $_.DirectoryName $releaseName)) -or
        (Test-Path -LiteralPath (Join-Path $qtBinDir $releaseName))
    })
if ($debugDlls.Count -gt 0) {
    throw "Debug Qt libraries were staged: $($debugDlls.Name -join ', ')"
}

$forbidden = @(Get-ChildItem -Path $Dest -Recurse -File |
    Where-Object { $_.Name -match '(?i)gsdll|gswin|soffice|libreoffice|ghostscript' })
if ($forbidden.Count -gt 0) {
    throw "Ghostscript or LibreOffice must not be bundled: $($forbidden.Name -join ', ')"
}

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

function Invoke-SmokeTest {
    param(
        [Parameter(Mandatory)][string]$Exe,
        [string[]]$Arguments = @()
    )
    $name = Split-Path -Leaf $Exe
    Write-Host "Smoke check: $name $($Arguments -join ' ')"
    $process = Start-Process -FilePath $Exe -ArgumentList $Arguments -WorkingDirectory $Dest -PassThru -WindowStyle Hidden
    if (-not $process.WaitForExit(15000)) {
        try { $process.Kill() } catch { }
        throw "$name did not exit within 15 seconds."
    }
    if ($process.ExitCode -ne 0) {
        throw "$name exited with code $($process.ExitCode). The package was not created."
    }
}

Invoke-SmokeTest -Exe (Join-Path $Dest 'Averunie.exe') -Arguments '--version'
Invoke-SmokeTest -Exe (Join-Path $Dest 'averunie-cli.exe') -Arguments '--version'

# The smoke test runs in portable mode and may create a database, logs, or
# cache files. A distribution ships those directories empty.
foreach ($runtimeDirectory in 'data', 'cache', 'logs') {
    $runtimePath = Join-Path $Dest $runtimeDirectory
    if (Test-Path -LiteralPath $runtimePath) {
        Get-ChildItem -LiteralPath $runtimePath -Force | Remove-Item -Recurse -Force
    } else {
        New-Item -ItemType Directory -Force -Path $runtimePath | Out-Null
    }
}

# ------------------------------------------------------------------- ZIP ----

Write-Host "Creating '$ZipPath'..."
Compress-Archive -Path $Dest -DestinationPath $ZipPath -CompressionLevel Optimal

Write-Host "Portable distribution ready: $ZipPath"
