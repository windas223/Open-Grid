[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$JuceRoot,
    [Parameter(Mandatory)][string]$Destination
)

$ErrorActionPreference = 'Stop'
$project = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$juce = (Get-Item -LiteralPath $JuceRoot).FullName
$destinationPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)

foreach ($file in @('CMakeLists.txt', 'modules/juce_core/juce_core.h', 'extras/Build/CMake/JUCEUtils.cmake')) {
    if (-not (Test-Path -LiteralPath (Join-Path $juce $file) -PathType Leaf)) {
        throw "The JUCE checkout is missing $file"
    }
}

if ($destinationPath.TrimEnd('\') -eq $project.TrimEnd('\') -or
    ($destinationPath.TrimEnd('\') + '\').StartsWith(($juce.TrimEnd('\') + '\'), [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Use a new staging folder outside the JUCE checkout.'
}
if (Test-Path -LiteralPath $destinationPath) {
    throw 'The staging folder already exists. Use a new destination.'
}
Copy-Item -LiteralPath (Join-Path $project 'Source/ThirdParty') -Destination (Join-Path $sdk.FullName 'Source') -Recurse

$sdk = New-Item -ItemType Directory -Path $destinationPath
foreach ($part in @('Core', 'Plugin', 'UI')) {
    $target = New-Item -ItemType Directory -Path (Join-Path $sdk.FullName "Source/$part")
    Get-ChildItem -LiteralPath (Join-Path $project "Source/$part") -File |
        Where-Object Extension -In '.h', '.cpp' |
        Copy-Item -Destination $target.FullName
}

$juceTarget = New-Item -ItemType Directory -Path (Join-Path $sdk.FullName 'JUCE')
foreach ($part in @('modules', 'extras', 'CMakeLists.txt')) {
    Copy-Item -LiteralPath (Join-Path $juce $part) -Destination $juceTarget.FullName -Recurse
}
Get-ChildItem -LiteralPath $juce -File |
    Where-Object { $_.Name -match '^(LICENSE|LICENCE|COPYING|NOTICE)' } |
    Copy-Item -Destination $juceTarget.FullName
Copy-Item -LiteralPath (Join-Path $project 'THIRD_PARTY_NOTICES.md') -Destination $sdk.FullName
Write-Output $sdk.FullName
