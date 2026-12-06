# Configure and build Averunie on Windows with MSVC x64 and Ninja.
#
# The MSVC environment is imported into this PowerShell process only; system
# configuration is never changed. CMake, Ninja and Qt must already be available
# (see tools/build/README.md).

[CmdletBinding()]
param(
    [ValidateSet('windows-release', 'windows-debug', 'windows-tests')]
    [string]$Preset = 'windows-release'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot 'vs-environment.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path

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

foreach ($tool in 'cmake', 'ninja') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "$tool was not found on PATH. Install CMake 3.28 or newer and Ninja."
    }
}

Get-VsDevEnvironment -Architecture x64

Push-Location $repoRoot
try {
    Write-Host "Configuring preset '$Preset'..."
    Invoke-Native cmake @('--preset', $Preset)

    Write-Host "Building preset '$Preset'..."
    Invoke-Native cmake @('--build', '--preset', $Preset)
}
finally {
    Pop-Location
}

Write-Host "Build finished: $Preset"
