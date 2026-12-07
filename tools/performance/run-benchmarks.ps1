# Build and run the Averunie performance benchmarks.
#
# Uses the windows-release preset (overridden to build the test tree) and
# writes the human-readable and JSON results to
#
#     build/benchmarks/results/<timestamp>/
#
# together with a machine description. Run this on the fixed reference
# machine: the numbers are only comparable between runs on identical
# hardware, toolchain and corpus.

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot '..\build\vs-environment.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$buildDir = Join-Path $repoRoot 'build\benchmarks'
$timestamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$resultsDir = Join-Path $buildDir "results\$timestamp"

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
    Write-Host "Configuring benchmarks with the 'windows-release' preset..."
    Invoke-Native cmake @(
        '--preset', 'windows-release',
        '-B', $buildDir,
        '-DAVERUNIE_BUILD_TESTS=ON'
    )

    Write-Host 'Building benchmarks...'
    try {
        Invoke-Native cmake @(
            '--build', $buildDir,
            '--target', 'averunie_startup_benchmark', 'averunie_memory_benchmark'
        )
    }
    catch {
        throw "Failed to build the benchmarks. Make sure tests/CMakeLists.txt contains 'add_subdirectory(performance)'. $_"
    }

    $benchmarkDir = Join-Path $buildDir 'tests\performance'
    $startupExe = Join-Path $benchmarkDir 'averunie_startup_benchmark.exe'
    $memoryExe = Join-Path $benchmarkDir 'averunie_memory_benchmark.exe'
    foreach ($executable in @($startupExe, $memoryExe)) {
        if (-not (Test-Path -LiteralPath $executable)) {
            throw "Benchmark executable '$executable' was not produced."
        }
    }

    New-Item -ItemType Directory -Force -Path $resultsDir | Out-Null

    $machine = [ordered]@{
        timestamp    = $timestamp
        computer     = $env:COMPUTERNAME
        processor    = $env:PROCESSOR_IDENTIFIER
        architecture = $env:PROCESSOR_ARCHITECTURE
        cores        = $env:NUMBER_OF_PROCESSORS
        os           = [System.Environment]::OSVersion.VersionString
        buildPreset  = 'windows-release'
    }
    $machine | ConvertTo-Json | Set-Content -Path (Join-Path $resultsDir 'machine.json') -Encoding utf8
    $machine.GetEnumerator() | ForEach-Object { "$($_.Key): $($_.Value)" } |
        Set-Content -Path (Join-Path $resultsDir 'machine.txt') -Encoding utf8

    Write-Host 'Running startup and throughput benchmark...'
    & $startupExe | Tee-Object -FilePath (Join-Path $resultsDir 'startup.txt')
    if ($LASTEXITCODE -ne 0) {
        throw "averunie_startup_benchmark failed with exit code $LASTEXITCODE."
    }
    & $startupExe --json | Set-Content -Path (Join-Path $resultsDir 'startup.json') -Encoding utf8

    Write-Host 'Running memory benchmark...'
    & $memoryExe | Tee-Object -FilePath (Join-Path $resultsDir 'memory.txt')
    if ($LASTEXITCODE -ne 0) {
        throw "averunie_memory_benchmark failed with exit code $LASTEXITCODE."
    }
    & $memoryExe --json | Set-Content -Path (Join-Path $resultsDir 'memory.json') -Encoding utf8
}
finally {
    Pop-Location
}

Write-Host "Benchmark results written to $resultsDir"
