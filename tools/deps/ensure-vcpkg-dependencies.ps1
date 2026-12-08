# Installs vcpkg dependencies, retrying around flaky mirror downloads.
#
# When a source archive cannot be fetched by vcpkg's curl, this script reads the
# failing URL and expected file name from the vcpkg log, retrieves the same
# archive through the platform HTTP stack (or codeload for GitHub archives),
# verifies it against the SHA-512 pinned in the portfile, and retries.
#
# Nothing is installed globally: vcpkg lives under .deps/vcpkg and the
# triplet's packages under .deps/vcpkg/installed.

[CmdletBinding()]
param(
    [string[]]$Packages = @('onnxruntime'),
    [string]$Triplet = 'x64-windows-static-md',
    [int]$MaxAttempts = 40
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$vcpkg = Join-Path $repoRoot '.deps\vcpkg\vcpkg.exe'
$log = Join-Path $repoRoot '.deps\vcpkg-install.log'

if (-not (Test-Path -LiteralPath $vcpkg)) {
    throw "vcpkg was not bootstrapped: $vcpkg"
}

$vsWhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = (& $vsWhere -latest -products * -property installationPath | Select-Object -First 1)
if (-not $vsPath) {
    throw 'Visual Studio was not found.'
}
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
$vsCMake = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
$vsNinja = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
$env:PATH = "$vsCMake;$vsNinja;$env:PATH"
$env:VCPKG_FORCE_SYSTEM_BINARIES = '1'

for ($attempt = 1; $attempt -le $MaxAttempts; ++$attempt) {
    Write-Host "vcpkg attempt $attempt of $MaxAttempts"
    cmd /c "call `"$vcvars`" >nul 2>&1 && `"$vcpkg`" install $($Packages -join ' ') --triplet $Triplet --clean-after-build > `"$log`" 2>&1"
    if ($LASTEXITCODE -eq 0) {
        Write-Host "All dependencies are installed."
        exit 0
    }

    $lines = Get-Content -LiteralPath $log
    $download = $lines | Select-String -Pattern 'Downloading (\S+) -> (\S+)$' | Select-Object -Last 1
    if (-not $download) {
        Write-Host 'vcpkg failed without a recoverable download error.'
        $lines | Select-Object -Last 25
        exit 1
    }
    $url = $download.Matches[0].Groups[1].Value
    $fileName = $download.Matches[0].Groups[2].Value

    $portMatch = $lines | Select-String -Pattern 'ports[/\\]([^/\\]+)[/\\]portfile\.cmake' | Select-Object -Last 1
    $expected = @()
    if ($portMatch) {
        $port = $portMatch.Matches[0].Groups[1].Value
        $portfile = Join-Path $repoRoot ".deps\vcpkg\ports\$port\portfile.cmake"
        if (Test-Path -LiteralPath $portfile) {
            $expected = (Select-String -Path $portfile -Pattern 'SHA512\s+([0-9a-f]{128})' -AllMatches).Matches |
                ForEach-Object { $_.Groups[1].Value }
        }
    }

    $target = Join-Path $repoRoot ".deps\vcpkg\downloads\$fileName"
    $urls = @()
    if ($url -match '^https://github\.com/([^/]+)/([^/]+)/archive/(.+)\.tar\.gz$') {
        $urls += "https://codeload.github.com/$($Matches[1])/$($Matches[2])/tar.gz/$($Matches[3])"
    }
    $urls += $url

    $fetched = $false
    foreach ($candidate in $urls) {
        Write-Host "Fetching $fileName from $candidate"
        curl.exe -sS -L --retry 3 --retry-delay 2 -o $target $candidate
        if (-not (Test-Path -LiteralPath $target)) {
            continue
        }
        $actual = (Get-FileHash -LiteralPath $target -Algorithm SHA512).Hash.ToLower()
        if ($expected.Count -eq 0 -or $expected -contains $actual) {
            $fetched = $true
            break
        }
        Write-Warning "Hash mismatch for $fileName; trying another source."
        Remove-Item -LiteralPath $target -Force
    }
    if (-not $fetched) {
        Write-Host "Could not fetch a verified copy of $fileName."
        exit 1
    }
}

Write-Host "Dependencies were not installed after $MaxAttempts attempts."
exit 1
