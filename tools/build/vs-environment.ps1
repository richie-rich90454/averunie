# Locates Visual Studio and imports the MSVC x64 developer environment into the
# current PowerShell process. Nothing is written to system settings, the registry
# or the machine-wide environment; only this process is modified.
#
# Dot-source this file and call Get-VsDevEnvironment.

function Get-VsDevEnvironment {
    [CmdletBinding()]
    param(
        [ValidateSet('x64', 'x86', 'arm64')]
        [string]$Architecture = 'x64'
    )

    $programFilesX86 = ${env:ProgramFiles(x86)}
    if ([string]::IsNullOrWhiteSpace($programFilesX86)) {
        throw 'ProgramFiles(x86) is not defined. This script requires 64-bit Windows.'
    }

    $vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) {
        throw "vswhere.exe was not found at '$vswhere'. Install Visual Studio 2022 with the 'Desktop development with C++' workload."
    }

    $installationPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($installationPath)) {
        throw "No Visual Studio installation with the MSVC x64 toolset was found. Install the 'Desktop development with C++' workload."
    }
    $installationPath = $installationPath.Trim()

    $vcvars = Join-Path $installationPath 'VC\Auxiliary\Build\vcvars64.bat'
    if (Test-Path -LiteralPath $vcvars) {
        $command = "call `"$vcvars`" >nul 2>&1 && set"
    }
    else {
        $vcvars = Join-Path $installationPath 'Common7\Tools\VsDevCmd.bat'
        if (-not (Test-Path -LiteralPath $vcvars)) {
            throw "Neither vcvars64.bat nor VsDevCmd.bat exists under '$installationPath'."
        }
        $command = "call `"$vcvars`" -arch=$Architecture -host_arch=x64 >nul 2>&1 && set"
    }

    $environment = & cmd.exe /c $command
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to initialize the MSVC $Architecture environment using '$vcvars'."
    }

    foreach ($line in $environment) {
        if ($line -match '^([^=]+)=(.*)$') {
            Set-Item -Path ("env:" + $matches[1]) -Value $matches[2]
        }
    }

    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        throw 'cl.exe is still unavailable after initializing the MSVC environment.'
    }

    Write-Host "MSVC $Architecture environment ready (Visual Studio: $installationPath)"
}
