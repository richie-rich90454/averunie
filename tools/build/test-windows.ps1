# Configure, build and run the Averunie test suite on Windows (CTest).
#
# The MSVC environment is imported into this PowerShell process only; system
# configuration is never changed.

[CmdletBinding()]
param(
    [ValidateSet('windows-tests')]
    [string]$Preset = 'windows-tests'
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

foreach ($tool in 'cmake', 'ninja', 'ctest') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "$tool was not found on PATH. Install CMake 3.28 or newer, Ninja and CTest."
    }
}

Get-VsDevEnvironment -Architecture x64

Push-Location $repoRoot
try {
    Write-Host "Configuring preset '$Preset'..."
    Invoke-Native cmake @('--preset', $Preset)

    Write-Host "Building preset '$Preset'..."
    Invoke-Native cmake @('--build', '--preset', $Preset)

    Write-Host "Running tests (CTest preset '$Preset')..."
    Invoke-Native ctest @('--preset', $Preset)
}
finally {
    Pop-Location
}

Write-Host 'All tests passed.'
