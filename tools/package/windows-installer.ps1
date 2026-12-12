# Builds the Windows installer from the portable package with Inno Setup.
#
# The portable directory must already exist (tools/package/package-windows.ps1).

[CmdletBinding()]
param(
    [string]$Version,
    [string]$PortableDir
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $PortableDir) {
    $PortableDir = Join-Path $repoRoot 'dist\Averunie-x64-portable'
}
if (-not $Version) {
    $cmake = Get-Content -LiteralPath (Join-Path $repoRoot 'CMakeLists.txt') -Raw
    if ($cmake -match 'VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
        $Version = $Matches[1]
    } else {
        throw 'Could not determine the project version from CMakeLists.txt.'
    }
}
if (-not (Test-Path -LiteralPath (Join-Path $PortableDir 'Averunie.exe'))) {
    throw "The portable package is missing at $PortableDir. Run package-windows.ps1 first."
}

$isccCandidates = @(
    (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
    (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe')
)
$iscc = $isccCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $iscc) {
    throw 'ISCC.exe (Inno Setup 6) was not found. Install Inno Setup to build the installer.'
}

$script = Join-Path $PSScriptRoot 'windows-installer.iss'
& $iscc "/DAppVersion=$Version" "/DSourceDir=$PortableDir" $script
if ($LASTEXITCODE -ne 0) {
    throw "Inno Setup failed with exit code $LASTEXITCODE."
}

$installer = Join-Path $repoRoot "dist\Averunie-$Version-win64-setup.exe"
if (-not (Test-Path -LiteralPath $installer)) {
    throw "The installer was not produced at $installer."
}
Write-Host "Windows installer ready: $installer"

