<#
.SYNOPSIS
    Generates a multi-size Windows icon (averunie.ico) from resources/icons/averunie.svg.

.DESCRIPTION
    Requires ImageMagick 7 (magick.exe). Searches the standard install location
    first, then PATH. Fails loudly instead of leaving a missing or broken icon
    behind: the SVG is rendered at every size, and the resulting ICO header is
    verified before the file is kept.

.PARAMETER SvgPath
    Source SVG. Defaults to resources/icons/averunie.svg in this repository.

.PARAMETER OutputPath
    Destination ICO. Defaults to averunie.ico next to this script.
#>
[CmdletBinding()]
param(
    [string]$SvgPath,
    [string]$OutputPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$repositoryRoot = Split-Path -Parent (Split-Path -Parent $scriptDirectory)

if (-not $SvgPath) {
    $SvgPath = Join-Path $repositoryRoot 'resources\icons\averunie.svg'
}
if (-not $OutputPath) {
    $OutputPath = Join-Path $scriptDirectory 'averunie.ico'
}

if (-not (Test-Path -LiteralPath $SvgPath -PathType Leaf)) {
    throw "Source SVG not found: $SvgPath"
}

$magickCandidates = @(
    'C:\Program Files\ImageMagick-7.1.2-Q16\magick.exe'
)
$magickOnPath = Get-Command magick.exe -ErrorAction SilentlyContinue
if ($magickOnPath) {
    $magickCandidates += $magickOnPath.Source
}
$magick = $magickCandidates |
    Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } |
    Select-Object -First 1

if (-not $magick) {
    throw 'ImageMagick 7 (magick.exe) was not found. Install it or add it to PATH; no icon was generated.'
}

$sizes = @(16, 20, 24, 32, 40, 48, 64, 128, 256)
$temporaryDirectory = Join-Path ([System.IO.Path]::GetTempPath()) ("averunie-icons-" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $temporaryDirectory | Out-Null

try {
    $renderedPngs = @()
    foreach ($size in $sizes) {
        $pngPath = Join-Path $temporaryDirectory "averunie-$size.png"
        # Render the vector at high density, then downsample to the exact size.
        & $magick -background none -density 384 $SvgPath -resize "${size}x${size}" $pngPath
        if ($LASTEXITCODE -ne 0) {
            throw "ImageMagick failed while rendering the SVG at ${size}x${size} (exit code $LASTEXITCODE)."
        }
        if (-not (Test-Path -LiteralPath $pngPath -PathType Leaf)) {
            throw "ImageMagick reported success but did not produce ${size}x${size} output. The SVG delegate may be missing."
        }
        $renderedPngs += $pngPath
    }

    $temporaryIco = Join-Path $temporaryDirectory 'averunie.ico'
    & $magick $renderedPngs $temporaryIco
    if ($LASTEXITCODE -ne 0) {
        throw "ImageMagick failed while assembling the ICO (exit code $LASTEXITCODE)."
    }

    $bytes = [System.IO.File]::ReadAllBytes($temporaryIco)
    if ($bytes.Length -lt 6) {
        throw 'The generated ICO is empty or truncated.'
    }
    $reserved = [System.BitConverter]::ToUInt16($bytes, 0)
    $type = [System.BitConverter]::ToUInt16($bytes, 2)
    $imageCount = [System.BitConverter]::ToUInt16($bytes, 4)
    if ($reserved -ne 0 -or $type -ne 1) {
        throw 'The generated file is not a valid ICO (bad header).'
    }
    if ($imageCount -ne $sizes.Count) {
        throw "Expected $($sizes.Count) images in the ICO, found $imageCount."
    }

    Copy-Item -LiteralPath $temporaryIco -Destination $OutputPath -Force
    Write-Host "Wrote $OutputPath with $imageCount images: $($sizes -join ', ')."
}
finally {
    Remove-Item -LiteralPath $temporaryDirectory -Recurse -Force -ErrorAction SilentlyContinue
}
