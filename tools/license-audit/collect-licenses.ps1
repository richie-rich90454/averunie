# Collect third-party license texts from the local dependency tree and generate
# an auditable software bill of materials (SBOM).
#
# Outputs (under licenses/ by default):
#   application/ qt/ qpdf/ tesseract/ leptonica/ onnxruntime/ fonts/ other/
#   SBOM.md
#   dependencies.json
#
# A license text is only ever copied verbatim from the dependency tree. When no
# text can be found the SBOM records "missing - requires review"; no license is
# guessed or invented.

[CmdletBinding()]
param(
    [string]$Manifest = (Join-Path $PSScriptRoot 'manifest.json'),
    [string]$OutputRoot
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $OutputRoot) {
    $OutputRoot = Join-Path $repoRoot 'licenses'
}
if (-not (Test-Path -LiteralPath $Manifest)) {
    throw "Dependency manifest not found: $Manifest"
}
$manifestData = Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json

foreach ($category in 'application', 'qt', 'qpdf', 'tesseract', 'leptonica', 'onnxruntime', 'fonts', 'other') {
    New-Item -ItemType Directory -Force -Path (Join-Path $OutputRoot $category) | Out-Null
}

function Write-Utf8NoBom {
    param(
        [Parameter(Mandatory)][string]$Path,
        [Parameter(Mandatory)][string]$Text
    )
    [System.IO.File]::WriteAllText($Path, $Text, (New-Object System.Text.UTF8Encoding($false)))
}

function Copy-LicenseTexts {
    param([Parameter(Mandatory)]$Dependency)

    $copied = New-Object System.Collections.Generic.List[string]
    $seenNames = @{}

    foreach ($root in @($Dependency.searchRoots)) {
        if ([string]::IsNullOrWhiteSpace($root)) { continue }
        $absoluteRoot = Join-Path $repoRoot $root
        if (-not (Test-Path -LiteralPath $absoluteRoot)) { continue }

        foreach ($pattern in @($Dependency.licenseFilePatterns)) {
            if ([string]::IsNullOrWhiteSpace($pattern)) { continue }
            Get-ChildItem -Path $absoluteRoot -Recurse -File -Filter $pattern -ErrorAction SilentlyContinue |
                Sort-Object { $_.FullName.Length }, FullName |
                ForEach-Object {
                    if ($seenNames.ContainsKey($_.Name)) { return }
                    $seenNames[$_.Name] = $true

                    $destinationName = "$($Dependency.id)__$($_.Name)"
                    $destination = Join-Path (Join-Path $OutputRoot $Dependency.category) $destinationName
                    Copy-Item -LiteralPath $_.FullName -Destination $destination -Force
                    $copied.Add("$($Dependency.category)/$destinationName")
                }
        }
    }

    return $copied
}

$components = New-Object System.Collections.Generic.List[object]

# ----------------------------------------------------------- application ----

$application = $manifestData.application
$applicationFiles = @()
$applicationStatus = 'missing - requires review'
$applicationLicensePath = Join-Path $repoRoot $application.licenseFile
if (Test-Path -LiteralPath $applicationLicensePath) {
    $applicationDestination = Join-Path (Join-Path $OutputRoot 'application') 'LICENSE'
    Copy-Item -LiteralPath $applicationLicensePath -Destination $applicationDestination -Force
    $applicationFiles = @('application/LICENSE')
    $applicationStatus = 'present'
}
$components.Add([pscustomobject]@{
    id              = 'application'
    name            = $application.name
    version         = $application.version
    declaredLicense = $application.license
    role            = 'application'
    sourceUrl       = $application.sourceUrl
    category        = 'application'
    status          = $applicationStatus
    licenseFiles    = $applicationFiles
})

# ------------------------------------------------------------ dependencies --

foreach ($dependency in $manifestData.dependencies) {
    $role = [string]$dependency.role
    $licenseFiles = @()
    $status = ''

    if ($role -like 'bundled*') {
        $licenseFiles = @(Copy-LicenseTexts -Dependency $dependency)
        if ($licenseFiles.Count -gt 0) {
            $status = 'present'
        }
        else {
            $status = 'missing - requires review'
        }
    }
    elseif ($role -eq 'not-bundled') {
        $status = 'not bundled'
    }
    else {
        throw "Unknown distribution role '$role' for dependency '$($dependency.id)'."
    }

    $components.Add([pscustomobject]@{
        id              = $dependency.id
        name            = $dependency.name
        version         = $dependency.version
        declaredLicense = $dependency.license
        role            = $role
        sourceUrl       = $dependency.sourceUrl
        category        = $dependency.category
        status          = $status
        licenseFiles    = $licenseFiles
    })
}

# ---------------------------------------------------------------- SBOM.md ---

function Format-Cell {
    param([AllowNull()][string]$Value)
    if ($null -eq $Value) { return '' }
    return $Value.Replace('|', '\|')
}

$sbom = New-Object System.Text.StringBuilder
[void]$sbom.AppendLine('# Software Bill of Materials')
[void]$sbom.AppendLine()
[void]$sbom.AppendLine('Generated by `tools/license-audit/collect-licenses.ps1` from `tools/license-audit/manifest.json`.')
[void]$sbom.AppendLine('Do not edit this file by hand; regenerate it after updating the manifest or the dependency tree.')
[void]$sbom.AppendLine()
[void]$sbom.AppendLine('The declared license column records the policy in the manifest. A component whose')
[void]$sbom.AppendLine('license text could not be found locally is marked `missing - requires review` and')
[void]$sbom.AppendLine('must not be treated as audited.')
[void]$sbom.AppendLine()
[void]$sbom.AppendLine('| Component | Version | Declared license | Distribution role | Source | License text |')
[void]$sbom.AppendLine('|---|---|---|---|---|---|')
foreach ($component in $components) {
    $cells = @(
        (Format-Cell $component.name),
        (Format-Cell $component.version),
        (Format-Cell $component.declaredLicense),
        (Format-Cell $component.role),
        (Format-Cell $component.sourceUrl),
        (Format-Cell $component.status)
    )
    $row = '| {0} | {1} | {2} | {3} | {4} | {5} |' -f $cells
    [void]$sbom.AppendLine($row)
}
[void]$sbom.AppendLine()
[void]$sbom.AppendLine('## Excluded components')
[void]$sbom.AppendLine()
[void]$sbom.AppendLine('Ghostscript and LibreOffice are external integrations and are not bundled with Averunie.')
[void]$sbom.AppendLine('If either becomes bundled, its distribution policy must be re-audited.')
[void]$sbom.AppendLine()
[void]$sbom.AppendLine('## Reminder')
[void]$sbom.AppendLine()
[void]$sbom.AppendLine('Every bundled release component must be audited independently. The manifest table is an')
[void]$sbom.AppendLine('architectural policy, not a substitute for examining the precise license files of each')
[void]$sbom.AppendLine('release.')

Write-Utf8NoBom -Path (Join-Path $OutputRoot 'SBOM.md') -Text $sbom.ToString()

# -------------------------------------------------------- dependencies.json -

$json = [ordered]@{
    application = [ordered]@{
        name                = $application.name
        version             = $application.version
        declaredLicense     = $application.license
        sourceUrl           = $application.sourceUrl
        licenseTextStatus   = $applicationStatus
        licenseFiles        = @($applicationFiles)
    }
    components  = @($components | ForEach-Object {
        [ordered]@{
            id                  = $_.id
            name                = $_.name
            version             = $_.version
            declaredLicense     = $_.declaredLicense
            distributionRole    = $_.role
            sourceUrl           = $_.sourceUrl
            category            = $_.category
            licenseTextStatus   = $_.status
            licenseFiles        = @($_.licenseFiles)
        }
    })
}
Write-Utf8NoBom -Path (Join-Path $OutputRoot 'dependencies.json') -Text ($json | ConvertTo-Json -Depth 8)

# ----------------------------------------------------------------- summary --

$missing = @($components | Where-Object { $_.status -eq 'missing - requires review' })
Write-Host "License audit written to '$OutputRoot'."
if ($missing.Count -gt 0) {
    Write-Warning "$($missing.Count) component(s) have no local license text and require review: $(($missing | ForEach-Object { $_.id }) -join ', ')"
}
